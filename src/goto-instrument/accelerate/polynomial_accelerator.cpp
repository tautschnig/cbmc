/*******************************************************************\

Module: Loop Acceleration

Author: Matt Lewis

\*******************************************************************/

/// \file
/// Loop Acceleration

#include "polynomial_accelerator.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/expr_iterator.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>

#include <goto-programs/goto_program.h>

#include <ansi-c/expr2c.h>

#include "accelerator.h"
#include "closed_form_solver.h"
#include "cone_of_influence.h"
#include "overflow_instrumenter.h"
#include "scratch_program.h"
#include "util.h"

#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

/// \return true if \p path assigns a nondet value to a variable of a type
///   that bind_nondet_values does not bind, and reads the variable later.
///   precondition and do_nonrecursive copy the nondet value textually, and
///   each copy would be an independent value, e.g. the fresh array of an
///   inner accelerator's array writes in the constraints on its elements and
///   in its assignment to the written array.
static bool reads_nondet_aggregate(const patht &path)
{
  std::set<irep_idt> nondet;
  bool reads = false;
  const auto check = [&nondet, &reads](const exprt &expr)
  {
    for(const irep_idt &identifier : find_symbol_identifiers(expr))
      reads = reads || nondet.count(identifier) != 0;
  };

  for(const path_nodet &node : path)
  {
    node.loc->apply(check);
    if(node.guard.is_not_nil())
      check(node.guard);
    if(reads)
      return true;

    if(
      node.loc->is_assign() && node.loc->assign_lhs().id() == ID_symbol &&
      node.loc->assign_rhs().id() == ID_side_effect &&
      to_side_effect_expr(node.loc->assign_rhs()).get_statement() ==
        ID_nondet &&
      !can_cast_type<bitvector_typet>(node.loc->assign_rhs().type()) &&
      node.loc->assign_rhs().type().id() != ID_bool)
    {
      nondet.insert(to_symbol_expr(node.loc->assign_lhs()).identifier());
    }
  }

  return false;
}

/// \return true if an assignment on \p path reads an array that \p path
///   writes an element of
static bool reads_written_array_in_assignment(const patht &path)
{
  std::set<irep_idt> written;
  for(const path_nodet &node : path)
  {
    if(node.loc->is_assign() && node.loc->assign_lhs().id() == ID_index)
    {
      const exprt &array = to_index_expr(node.loc->assign_lhs()).array();
      if(array.id() == ID_symbol)
        written.insert(to_symbol_expr(array).identifier());
    }
  }

  for(const path_nodet &node : path)
  {
    if(!node.loc->is_assign())
      continue;
    for(auto it = node.loc->assign_rhs().depth_cbegin();
        it != node.loc->assign_rhs().depth_cend();
        ++it)
    {
      if(
        it->id() == ID_index && to_index_expr(*it).array().id() == ID_symbol &&
        written.count(to_symbol_expr(to_index_expr(*it).array()).identifier()))
      {
        return true;
      }
    }
  }

  return false;
}

/// \return true if \p path assigns an array element
static bool writes_array(const patht &path)
{
  for(const path_nodet &node : path)
  {
    if(node.loc->is_assign() && node.loc->assign_lhs().id() == ID_index)
      return true;
  }
  return false;
}

/// \return true if \p identifier may flow into the index of an array element
///   or the pointer of a dereference that \p path assigns, following the
///   assignments to symbols along the path
static bool
flows_into_written_location(const patht &path, const irep_idt &identifier)
{
  std::set<irep_idt> tainted{identifier};
  const auto is_tainted = [&tainted](const exprt &expr)
  {
    for(const irep_idt &read : find_symbol_identifiers(expr))
    {
      if(tainted.count(read) != 0)
        return true;
    }
    return false;
  };

  for(const path_nodet &node : path)
  {
    if(!node.loc->is_assign())
      continue;

    const exprt &lhs = node.loc->assign_lhs();
    if(lhs.id() == ID_symbol)
    {
      if(is_tainted(node.loc->assign_rhs()))
        tainted.insert(to_symbol_expr(lhs).identifier());
      else
        tainted.erase(to_symbol_expr(lhs).identifier());
      continue;
    }

    for(exprt location = lhs; location.id() != ID_symbol;)
    {
      if(location.id() == ID_index)
      {
        if(is_tainted(to_index_expr(location).index()))
          return true;
        location = to_index_expr(location).array();
      }
      else if(location.id() == ID_member)
        location = to_member_expr(location).compound();
      else
        return is_tainted(location);
    }
  }

  return false;
}

bool polynomial_acceleratort::accelerate(
  patht &original_loop,
  path_acceleratort &accelerator)
{
  goto_programt::instructionst body;
  accelerator.clear();
  nonrecursive.clear();

  goto_programt bound_instructions;
  std::vector<symbol_exprt> nondet_values;
  patht loop =
    bind_nondet_values(original_loop, bound_instructions, nondet_values);

  if(reads_nondet_aggregate(loop))
    return false;

  for(patht::iterator it=loop.begin();
      it!=loop.end();
      ++it)
  {
    body.push_back(*(it->loc));
  }

  expr_sett targets;
  std::map<exprt, polynomialt> polynomials;
  scratch_programt program{symbol_table, message_handler, guard_manager};
  goto_programt::instructionst assigns;

  utils.find_modified(body, targets);

#ifdef DEBUG
  std::cout << "Polynomial accelerating program:\n";

  for(goto_programt::instructionst::iterator it=body.begin();
      it!=body.end();
      ++it)
  {
    it->output(std::cout);
  }

  std::cout << "Modified:\n";

  for(expr_sett::iterator it=targets.begin();
      it!=targets.end();
      ++it)
  {
    std::cout << expr2c(*it, ns) << '\n';
  }
#endif

  for(goto_programt::instructionst::iterator it=body.begin();
      it!=body.end();
      ++it)
  {
    if(it->is_assign() || it->is_decl())
    {
      assigns.push_back(*it);
    }
  }

  if(loop_counter.is_nil())
  {
    symbolt loop_sym=utils.fresh_symbol("polynomial::loop_counter",
        unsigned_poly_type());
    loop_counter=loop_sym.symbol_expr();
  }

  // Exact closed forms for the variables with triangular polynomial updates;
  // polynomials are fitted only for the others.
  closed_form_solvert exact{ns, loop_counter};
  exact.solve(loop);
  expr_sett exact_targets;
  std::map<exprt, expr_sett> fitted;

  for(expr_sett::iterator it=targets.begin();
      it!=targets.end();
      ++it)
  {
    polynomialt poly;
    exprt target=*it;
    expr_sett influence;
    goto_programt::instructionst sliced_assigns;

    cone_of_influence(assigns, target, sliced_assigns, influence);

    if(influence.find(target)==influence.end())
    {
#ifdef DEBUG
      std::cout << "Found nonrecursive expression: "
                << expr2c(target, ns) << '\n';
#endif

      nonrecursive.insert(target);
      continue;
    }

    if(target.id()==ID_index ||
       target.id()==ID_dereference)
    {
      // We can't accelerate a recursive indirect access...
      accelerator.dirty_vars.insert(target);
      continue;
    }

    if(target.type().id() != ID_signedbv && target.type().id() != ID_unsignedbv)
    {
      // Closed forms are polynomials over integers: recursively updated
      // variables of other types, such as Booleans or pointers, have none.
      // Nonrecursive ones were handled above.
      accelerator.dirty_vars.insert(target);
      continue;
    }

    if(exact.has_closed_form(target) && exact.to_polynomial(target, poly))
    {
      polynomials.insert(std::make_pair(target, poly));
      exact_targets.insert(target);
      continue;
    }

    if(fit_polynomial_sliced(sliced_assigns, target, influence, poly))
    {
      std::map<exprt, polynomialt> this_poly;
      this_poly[target]=poly;

      if(check_inductive(this_poly, assigns))
      {
        polynomials.insert(std::make_pair(target, poly));
        fitted.insert(std::make_pair(target, influence));
      }
      else
      {
        // Without a closed form, the accelerator would leave the target
        // unchanged.
        accelerator.dirty_vars.insert(target);
      }
    }
    else
    {
#ifdef DEBUG
      std::cout << "Failed to fit a polynomial for "
                << expr2c(target, ns) << '\n';
#endif
      accelerator.dirty_vars.insert(*it);
    }
  }

  // The path condition is evaluated at the start of each iteration. If it
  // reads a nonrecursive variable before the path assigns it, it reads the
  // value from the previous iteration, which the accelerator does not know
  // for the last iteration: the variable holds its final value there. The
  // single pass of cone_of_influence does not see this dependency between
  // iterations.
  if(!nonrecursive.empty())
  {
    exprt path_condition;
    try
    {
      path_condition = utils.precondition(loop);
    }
    catch(const std::string &)
    {
      return false;
    }
    catch(const char *)
    {
      return false;
    }

    for(const exprt &var : nonrecursive)
    {
      if(
        var.id() == ID_symbol &&
        has_symbol_expr(
          path_condition, to_symbol_expr(var).get_identifier(), false))
      {
#ifdef DEBUG
        std::cout << "Path condition reads nonrecursive variable "
                  << expr2c(var, ns) << " before it is assigned\n";
#endif
        return false;
      }
    }
  }

  // check_inductive checks each fitted polynomial with the other variables
  // fixed at their values before the iteration, which does not show that
  // polynomials that depend on each other are inductive: it accepted
  // s + i * n for `s += i; i++`. Check them together with the linear exact
  // closed forms. Non-linear ones would make that check expensive, so a
  // fitted polynomial that reads such a variable is not used.
  if(!fitted.empty() && polynomials.size() > 1)
  {
    std::map<exprt, polynomialt> joint;
    for(const auto &entry : polynomials)
    {
      const auto fitted_it = fitted.find(entry.first);
      if(fitted_it == fitted.end())
      {
        if(!exact.is_nonlinear(entry.first))
          joint.insert(entry);
        continue;
      }
      bool reads_nonlinear = false;
      for(const auto &read : fitted_it->second)
      {
        if(
          exact_targets.find(read) != exact_targets.end() &&
          exact.is_nonlinear(read))
        {
          reads_nonlinear = true;
        }
      }
      if(reads_nonlinear)
        accelerator.dirty_vars.insert(entry.first);
      else
        joint.insert(entry);
    }

    bool any_fitted = false;
    for(const auto &entry : joint)
      any_fitted |= fitted.find(entry.first) != fitted.end();

    if(any_fitted && !check_inductive(joint, assigns))
    {
      for(const auto &entry : fitted)
        accelerator.dirty_vars.insert(entry.first);
    }

    for(const auto &entry : fitted)
    {
      if(
        accelerator.dirty_vars.find(entry.first) !=
        accelerator.dirty_vars.end())
        polynomials.erase(entry.first);
    }
  }

#if 0
  if(polynomials.empty())
  {
    // return false;
  }

  if (!utils.check_inductive(polynomials, assigns)) {
    // They're not inductive :-(
    return false;
  }
#endif

  substitutiont stashed;
  stash_polynomials(program, polynomials, stashed, body);

  // Reads of arrays that the path also writes, see check_array_reads.
  std::map<exprt, exprt> write_indices;
  if(legacy_arrays && reads_written_array_in_assignment(loop))
    return false;
  bool reads_written_values = false;
  if(!utils.check_array_reads(
       loop, polynomials, nonrecursive, write_indices, reads_written_values))
  {
#ifdef DEBUG
    std::cout << "Path reads array elements written by earlier iterations\n";
#endif
    return false;
  }

  exprt guard;
  exprt guard_last;

  bool path_is_monotone = false;
  // The SAT-based monotonicity check needs the differences between
  // consecutive values of the polynomials to be evaluated without overflow,
  // see acceleration_utilst::do_assumptions.
  bool evaluate_differences = false;
  exprt side_condition = true_exprt{};

  // The exact closed forms of degree 2 or more compute binomials with a
  // division, which is exact only if the arithmetic does not overflow.
  bool any_nonlinear = false;
  exprt exact_no_overflow = true_exprt{};
  {
    goto_programt unused;
    overflow_instrumentert instrumenter{unused, nil_exprt{}, symbol_table};
    for(auto &entry : polynomials)
    {
      if(
        exact_targets.find(entry.first) == exact_targets.end() ||
        !exact.is_nonlinear(entry.first))
      {
        continue;
      }
      any_nonlinear = true;
      exprt overflow;
      instrumenter.overflow_expr(
        typecast_exprt{entry.second.to_expr(), entry.first.type()}, overflow);
      exact_no_overflow =
        and_exprt{exact_no_overflow, not_exprt{std::move(overflow)}};
    }
  }

  try
  {
    if(reads_written_values)
    {
      // The condition reads values written by earlier iterations, which the
      // monotonicity checks do not consider.
      path_is_monotone = false;
      guard = simplify_expr(not_exprt{utils.precondition(loop)}, ns);
    }
    else if(
      exact_targets.size() == polynomials.size() &&
      exact.feasible_iterations_form_interval(loop))
    {
      // Shown symbolically, see closed_form_solvert.
      path_is_monotone = true;
      side_condition = exact.side_condition();
      for(const auto &entry : stashed)
        replace_expr(entry.first, entry.second, side_condition);
      guard = simplify_expr(not_exprt{utils.precondition(loop)}, ns);
    }
    else if(any_nonlinear)
    {
      // The SAT-based check would have to reason about the non-linear closed
      // forms, which is expensive; use the quantified guard instead.
      path_is_monotone = false;
      guard = simplify_expr(not_exprt{utils.precondition(loop)}, ns);
    }
    else
    {
      path_is_monotone =
        utils.do_assumptions(polynomials, loop, guard, guard_manager);
      evaluate_differences = path_is_monotone;
    }
  }
  catch(const std::string &s)
  {
    // Couldn't do WP.
    std::cout << "Assumptions error: " << s << '\n';
    return false;
  }

  // Closed forms that widen loop-varying values are exact only if these stay
  // in range, see closed_form_solvert::exactness_condition.
  exprt exactness = exact.exactness_condition();
  for(const auto &entry : stashed)
    replace_expr(entry.first, entry.second, exactness);

  // The nondet values that each iteration may read afresh. Each of them is
  // replaced by values[loop_counter] for a fresh array of values: in the
  // quantified guard, in the final values of nonrecursive variables and in
  // the values written to arrays, which are all expressed for one iteration.
  // A monotone guard is assumed at the first and the last iteration only, so
  // it must not read such a value.
  exprt fixed = and_exprt{side_condition, exact_no_overflow, exactness};

  // An accelerator that writes arrays needs quantifiers anyway. If its guard
  // reads a nondet value, use the quantified guard, so that the value may
  // differ between iterations.
  if(path_is_monotone && writes_array(loop))
  {
    for(const symbol_exprt &value : nondet_values)
    {
      if(
        has_symbol_expr(guard, value.identifier(), false) &&
        !has_symbol_expr(fixed, value.identifier(), false))
      {
        path_is_monotone = false;
        evaluate_differences = false;
        guard = simplify_expr(not_exprt{utils.precondition(loop)}, ns);
        break;
      }
    }
  }

  if(path_is_monotone)
    fixed = and_exprt{fixed, guard};
  // If the path condition reads elements that earlier iterations wrote, it
  // relates the values of different iterations (e.g. a[i - 1] <= a[i] for a
  // sorted input), so the values stay the same for all iterations.
  const replace_mapt per_iteration =
    reads_written_values || legacy_arrays
      ? replace_mapt{}
      : per_iteration_values(loop, nondet_values, polynomials, fixed);

  guard_last=guard;

  // Conjuncts of a quantified guard that hold at an interval of iterations
  // (see closed_form_solvert::condition_shape) are checked at the first and
  // the last iteration only, instead of inside the quantifier. Conjuncts
  // that read a nondet value stay quantified, so that the value may be
  // chosen per iteration.
  exprt::operandst at_ends;
  exprt::operandst at_ends_side_conditions;
  if(!path_is_monotone)
  {
    exprt::operandst quantified;
    std::vector<exprt> todo{guard};
    while(!todo.empty())
    {
      exprt conjunct = std::move(todo.back());
      todo.pop_back();
      if(conjunct.id() == ID_and)
      {
        todo.insert(
          todo.end(), conjunct.operands().rbegin(), conjunct.operands().rend());
        continue;
      }

      bool reads_nondet = false;
      for(const symbol_exprt &value : nondet_values)
        reads_nondet |= has_symbol_expr(conjunct, value.identifier(), false);
      const closed_form_solvert::shapet shape =
        reads_nondet ? closed_form_solvert::shapet::UNKNOWN
                     : exact.condition_shape(conjunct);
      if(
        shape == closed_form_solvert::shapet::UP ||
        shape == closed_form_solvert::shapet::DOWN ||
        shape == closed_form_solvert::shapet::INTERVAL)
      {
        at_ends.push_back(conjunct);
        at_ends_side_conditions.push_back(exact.side_condition());
      }
      else
        quantified.push_back(std::move(conjunct));
    }

    if(!at_ends.empty())
      guard_last = conjunction(quantified);
  }

  if(!per_iteration.empty())
  {
    // The guard of the first iteration.
    replace_expr(per_iteration, guard);
    replace_expr(loop_counter, from_integer(0, loop_counter.type()), guard);
  }

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    replace_expr(it->first, it->second.to_expr(), guard_last);
  }

  // guard_last is assumed after the written arrays have been assigned their
  // values after the last iteration, see check_array_reads.
  if(!utils.read_initial_values(write_indices, stashed, guard_last))
    return false;

  if(path_is_monotone)
  {
    // OK cool -- the path is monotone, so we can just assume the condition for
    // the first and last iterations.
    replace_expr(
      loop_counter,
      minus_exprt(loop_counter, from_integer(1, loop_counter.type())),
      guard_last);
    // simplify(guard_last, ns);
    guard_last = and_exprt{guard_last, side_condition};
  }
  else
  {
    // The path is not monotone, so we need to introduce a quantifier to ensure
    // that the condition held for all 0 <= k < n.
    symbolt k_sym=utils.fresh_symbol("polynomial::k", unsigned_poly_type());
    const symbol_exprt k = k_sym.symbol_expr();

    const and_exprt k_bound(
      binary_relation_exprt(from_integer(0, k.type()), ID_le, k),
      binary_relation_exprt(k, ID_lt, loop_counter));
    // Also require the closed forms to be exact at every iteration k.
    guard_last = and_exprt{guard_last, exact_no_overflow};
    // The polynomials describe the state at the start of iteration
    // loop_counter, so the guard reads that iteration's values.
    replace_expr(per_iteration, guard_last);
    replace_expr(loop_counter, k, guard_last);

    // Use one quantifier per conjunct of the condition, which is equivalent.
    // Each quantifier then has a smaller body, which made Z3 find models more
    // reliably than a single quantifier.
    exprt::operandst conjuncts;
    std::vector<exprt> todo{guard_last};
    while(!todo.empty())
    {
      exprt conjunct = std::move(todo.back());
      todo.pop_back();
      if(conjunct.id() == ID_and)
      {
        // keep the order of the operands
        todo.insert(
          todo.end(), conjunct.operands().rbegin(), conjunct.operands().rend());
      }
      else if(!conjunct.is_true())
      {
        // A conjunct that does not depend on the iteration holds in every
        // iteration if it holds in the first, which the accelerator assumes
        // (guard). Leaving it out avoids nesting the quantifiers of inner
        // accelerators that it may contain.
        if(!has_symbol_expr(conjunct, k.identifier(), false))
          continue;
        conjuncts.push_back(forall_exprt{k, implies_exprt{k_bound, conjunct}});
      }
    }

    guard_last = conjunction(conjuncts);

    if(!at_ends.empty())
    {
      // Each conjunct in at_ends holds at iteration 0, as the first
      // iteration's guard contains it. Assume it at iteration n - 1, too.
      // Its sub-terms and the closed forms that it reads are monotone in the
      // iteration; if they do not overflow at the first and the last
      // iteration, they are in range at every iteration in between, where
      // the bit-vector conjunct therefore equals the integer one, which holds
      // at an interval of iterations that contains 0 and n - 1.
      exprt last = conjunction(at_ends);
      for(auto &entry : polynomials)
        replace_expr(entry.first, entry.second.to_expr(), last);
      exprt first = last;
      replace_expr(loop_counter, from_integer(0, loop_counter.type()), first);
      replace_expr(
        loop_counter,
        minus_exprt{loop_counter, from_integer(1, loop_counter.type())},
        last);

      goto_programt unused;
      overflow_instrumentert instrumenter{unused, nil_exprt{}, symbol_table};
      exprt overflow_first;
      exprt overflow_last;
      instrumenter.overflow_expr(first, overflow_first);
      instrumenter.overflow_expr(last, overflow_last);

      exprt side_conditions = conjunction(at_ends_side_conditions);
      for(const auto &entry : stashed)
        replace_expr(entry.first, entry.second, side_conditions);

      guard_last = conjunction(
        {guard_last,
         last,
         not_exprt{overflow_last},
         not_exprt{overflow_first},
         side_conditions});
    }
  }

  // All our conditions are met -- we can finally build the accelerator!
  // It is of the form:
  //
  // assume(guard);
  // loop_counter=*;
  // target1=polynomial1;
  // target2=polynomial2;
  // ...
  // assume(guard);
  // assume(no overflows in previous code);

  // Choose the values that the path reads nondeterministically, once for
  // all iterations (see bind_nondet_values), or once per iteration.
  for(const symbol_exprt &value : nondet_values)
  {
    const auto per_iteration_it = per_iteration.find(value);
    const exprt &chosen = per_iteration_it == per_iteration.end()
                            ? static_cast<const exprt &>(value)
                            : to_index_expr(per_iteration_it->second).array();
    program.assign(
      chosen, side_effect_expr_nondett{chosen.type(), value.source_location()});
  }

  program.add(goto_programt::make_assumption(guard));

  program.assign(
    loop_counter,
    side_effect_expr_nondett(
      loop_counter.type(), loop_counter.source_location()));

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    program.assign(it->first, it->second.to_expr());
  }

  if(!exact_no_overflow.is_true())
    program.assume(exact_no_overflow);

  if(!exactness.is_true())
  {
    goto_programt unused;
    overflow_instrumentert instrumenter{unused, nil_exprt{}, symbol_table};
    exprt overflow;
    instrumenter.overflow_expr(exactness, overflow);
    program.assume(and_exprt{not_exprt{overflow}, exactness});
  }

  // Add in any array assignments we can do now.
  if(!utils.do_nonrecursive(
       assigns,
       polynomials,
       stashed,
       nonrecursive,
       program,
       per_iteration,
       write_indices))
  {
    // We couldn't model some of the array assignments with polynomials...
    // Unfortunately that means we just have to bail out.
#ifdef DEBUG
    std::cout << "Failed to accelerate a nonrecursive expression\n";
#endif
    return false;
  }

  program.add(goto_programt::make_assumption(guard_last));
  program.fix_types();

  if(evaluate_differences)
  {
    for(const auto &entry : polynomials)
    {
      const auto difference = utils.iteration_difference(entry.second);
      CHECK_RETURN(difference.has_value());
      program.assign(
        utils.fresh_symbol("polynomial::difference", difference->type())
          .symbol_expr(),
        *difference);
    }
  }

  // Compute the closed forms and their sub-terms once, before the overflow
  // checks are added for each arithmetic operation.
  utils.share_subterms(program);

  if(path_is_monotone)
  {
    utils.ensure_no_overflows(program);
  }

  // Each value read per iteration must have been replaced everywhere, see
  // per_iteration_values; otherwise iterations would read two different
  // values for one read.
  for(const auto &entry : per_iteration)
  {
    const irep_idt &identifier = to_symbol_expr(entry.first).identifier();
    for(const auto &instruction : program.instructions)
    {
      bool reads = false;
      instruction.apply(
        [&identifier, &reads](const exprt &expr)
        { reads = reads || has_symbol_expr(expr, identifier, false); });
      if(reads || has_symbol_expr(instruction.code(), identifier, false))
        return false;
    }
  }

  // The accelerator assumes that its own arithmetic does not overflow, and
  // overflows of the program's arithmetic are found in ordinary iterations,
  // so checks of the accelerator's arithmetic would only report overflows
  // that the assumptions exclude later.
  for(auto &instruction : program.instructions)
  {
    source_locationt &location = instruction.source_location_nonconst();
    location.add_pragma("disable:signed-overflow-check");
    location.add_pragma("disable:unsigned-overflow-check");
    location.add_pragma("disable:conversion-check");
  }

  accelerator.pure_accelerator.instructions.swap(program.instructions);

  return true;
}

replace_mapt polynomial_acceleratort::per_iteration_values(
  const patht &path,
  const std::vector<symbol_exprt> &nondet_values,
  std::map<exprt, polynomialt> &polynomials,
  const exprt &fixed)
{
  replace_mapt result;

  for(const symbol_exprt &value : nondet_values)
  {
    const irep_idt &identifier = value.identifier();

    if(has_symbol_expr(fixed, identifier, false))
      continue;

    bool in_closed_form = false;
    for(auto &entry : polynomials)
    {
      if(has_symbol_expr(entry.second.to_expr(), identifier, false))
        in_closed_form = true;
    }
    if(in_closed_form || flows_into_written_location(path, identifier))
      continue;

    const array_typet values_type{value.type(), infinity_exprt{c_index_type()}};
    const symbol_exprt values =
      utils.fresh_symbol("polynomial::nondet_values", values_type)
        .symbol_expr();
    result.emplace(
      value,
      index_exprt{
        values,
        typecast_exprt::conditional_cast(
          loop_counter, values_type.index_type())});
  }

  return result;
}

patht polynomial_acceleratort::bind_nondet_values(
  const patht &path,
  goto_programt &storage,
  std::vector<symbol_exprt> &nondet_values)
{
  // Only scalar values are bound: the types of aggregates may contain size
  // expressions (variable-length arrays, e.g. in the memcpy model) that
  // symbolic execution renames, so that a symbol of the declared type would
  // not match the type of the variable it is assigned to.
  const auto is_scalar = [](const typet &type)
  { return can_cast_type<bitvector_typet>(type) || type.id() == ID_bool; };

  const auto bind = [this, &nondet_values, &is_scalar](exprt &expr)
  {
    if(!has_subexpr(expr, ID_side_effect))
      return;

    for(auto it = expr.depth_begin(), end = expr.depth_end(); it != end; ++it)
    {
      if(
        it->id() == ID_side_effect &&
        to_side_effect_expr(*it).get_statement() == ID_nondet &&
        is_scalar(it->type()))
      {
        const symbol_exprt value =
          utils.fresh_symbol("polynomial::nondet", it->type()).symbol_expr();
        nondet_values.push_back(value);
        it.mutate() = value;
      }
    }
  };

  patht result;

  for(const path_nodet &node : path)
  {
    goto_programt::instructiont instruction = *node.loc;

    if(instruction.is_decl() && is_scalar(instruction.decl_symbol().type()))
    {
      // A declaration gives the variable a nondeterministic value.
      const symbol_exprt &symbol = instruction.decl_symbol();
      const symbol_exprt value =
        utils.fresh_symbol("polynomial::nondet", symbol.type()).symbol_expr();
      nondet_values.push_back(value);
      instruction = goto_programt::make_assignment(
        symbol, value, instruction.source_location());
    }
    else if(instruction.is_assign())
    {
      bind(instruction.assign_rhs_nonconst());
    }
    else if(instruction.has_condition())
    {
      exprt condition = instruction.condition();
      bind(condition);
      instruction.condition_nonconst() = condition;
    }

    exprt guard = node.guard;
    bind(guard);

    result.emplace_back(storage.add(std::move(instruction)), guard);
  }

  return result;
}

bool polynomial_acceleratort::fit_polynomial_sliced(
  goto_programt::instructionst &body,
  exprt &var,
  expr_sett &influence,
  polynomialt &polynomial)
{
  // These are the variables that var depends on with respect to the body.
  std::vector<expr_listt> parameters;
  std::set<std::pair<expr_listt, exprt> > coefficients;
  expr_listt exprs;
  scratch_programt program{symbol_table, message_handler, guard_manager};
  exprt overflow_var =
    utils.fresh_symbol("polynomial::overflow", bool_typet()).symbol_expr();
  overflow_instrumentert overflow(program, overflow_var, symbol_table);

#ifdef DEBUG
  std::cout << "Fitting a polynomial for " << expr2c(var, ns)
            << ", which depends on:\n";

  for(expr_sett::iterator it=influence.begin();
      it!=influence.end();
      ++it)
  {
    std::cout << expr2c(*it, ns) << '\n';
  }
#endif

  for(expr_sett::iterator it=influence.begin();
      it!=influence.end();
      ++it)
  {
    if(it->id()==ID_index ||
       it->id()==ID_dereference)
    {
      // Hack: don't accelerate variables that depend on arrays...
      return false;
    }

    exprs.clear();

    exprs.push_back(*it);
    parameters.push_back(exprs);

    exprs.push_back(loop_counter);
    parameters.push_back(exprs);
  }

  // N
  exprs.clear();
  exprs.push_back(loop_counter);
  parameters.push_back(exprs);

  // N^2
  exprs.push_back(loop_counter);
  // parameters.push_back(exprs);

  // Constant
  exprs.clear();
  parameters.push_back(exprs);

  if(!is_bitvector(var.type()))
  {
    // We don't really know how to accelerate non-bitvectors anyway...
    return false;
  }

  std::size_t width=to_bitvector_type(var.type()).get_width();
  CHECK_RETURN(width > 0);

  for(std::vector<expr_listt>::iterator it=parameters.begin();
      it!=parameters.end();
      ++it)
  {
    symbolt coeff=utils.fresh_symbol("polynomial::coeff",
        signedbv_typet(width));
    coefficients.insert(std::make_pair(*it, coeff.symbol_expr()));

    // Constrain the coefficient to a moderate magnitude. The fitting
    // constraints only pin the coefficients modulo 2^width, and because 2 is
    // not invertible modulo 2^width an under-determined coefficient has
    // multiple solutions that differ by 2^(width-1) (e.g. 2*c == -4 is solved
    // by both c == -2 and c == 2^(width-1) - 2). Without bounding the
    // magnitude, different SAT back-ends may return different solutions, some
    // of which are not inductive and hence get rejected -- making acceleration
    // depend on the solver. Bounding the magnitude selects the canonical
    // small-coefficient solution and makes the fit solver-independent. This
    // mirrors the constraint already used by
    // disjunctive_polynomial_accelerationt.
    program.assume(binary_relation_exprt(
      from_integer(-(1 << 10), signedbv_typet(width)),
      ID_lt,
      coeff.symbol_expr()));
    program.assume(binary_relation_exprt(
      coeff.symbol_expr(),
      ID_lt,
      from_integer(1 << 10, signedbv_typet(width))));
  }

  // Build a set of values for all the parameters that allow us to fit a
  // unique polynomial.

  // XXX
  // This isn't ok -- we're assuming 0, 1 and 2 are valid values for the
  // variables involved, but this might make the path condition UNSAT.  Should
  // really be solving the path constraints a few times to get valid probe
  // values...

  std::map<exprt, int> values;

  for(expr_sett::iterator it=influence.begin();
      it!=influence.end();
      ++it)
  {
    values[*it]=0;
  }

#ifdef DEBUG
  std::cout << "Fitting polynomial over " << values.size()
            << " variables\n";
#endif

  for(int n=0; n<=2; n++)
  {
    for(expr_sett::iterator it=influence.begin();
        it!=influence.end();
        ++it)
    {
      values[*it]=1;
      assert_for_values(program, values, coefficients, n, body, var, overflow);
      values[*it]=0;
    }
  }

  // Now just need to assert the case where all values are 0 and all are 2.
  assert_for_values(program, values, coefficients, 0, body, var, overflow);
  assert_for_values(program, values, coefficients, 2, body, var, overflow);

  for(expr_sett::iterator it=influence.begin();
      it!=influence.end();
      ++it)
  {
    values[*it]=2;
  }

  assert_for_values(program, values, coefficients, 2, body, var, overflow);

#ifdef DEBUG
  std::cout << "Fitting polynomial with program:\n";
  program.output(ns, irep_idt(), std::cout);
#endif

  // Now do an ASSERT(false) to grab a counterexample
  program.add(goto_programt::make_assertion(false_exprt()));

  // If the path is satisfiable, we've fitted a polynomial.  Extract the
  // relevant coefficients and return the expression.
  try
  {
    if(program.check_sat(guard_manager))
    {
      utils.extract_polynomial(program, coefficients, polynomial);
      return true;
    }
  }
  catch(const std::string &s)
  {
    std::cout << "Error in fitting polynomial SAT check: " << s << '\n';
  }
  catch(const char *s)
  {
    std::cout << "Error in fitting polynomial SAT check: " << s << '\n';
  }

  return false;
}

bool polynomial_acceleratort::fit_polynomial(
  goto_programt::instructionst &body,
  exprt &target,
  polynomialt &polynomial)
{
  goto_programt::instructionst sliced;
  expr_sett influence;

  cone_of_influence(body, target, sliced, influence);

  return fit_polynomial_sliced(sliced, target, influence, polynomial);
}

bool polynomial_acceleratort::fit_const(
  goto_programt::instructionst &body,
  exprt &target,
  polynomialt &poly)
{
  // unused parameters
  (void)body;
  (void)target;
  (void)poly;
  return false;

#if 0
  scratch_programt program(symbol_table, message_handler);

  program.append(body);
  program.add_instruction(ASSERT)->guard=equal_exprt(target, not_exprt(target));

  try
  {
    if(program.check_sat(false))
    {
#ifdef DEBUG
      std::cout << "Fitting constant, eval'd to: "
                << expr2c(program.eval(target), ns) << '\n';
#endif
      constant_exprt val=to_constant_expr(program.eval(target));
      mp_integer mp=binary2integer(val.get_value().c_str(), true);
      monomialt mon;
      monomialt::termt term;

      term.var=from_integer(1, target.type());
      term.exp=1;
      mon.terms.push_back(term);
      mon.coeff=mp.to_long();

      poly.monomials.push_back(mon);

      return true;
    }
  }
  catch(const std::string &s)
  {
    std::cout << "Error in fitting polynomial SAT check: " << s << '\n';
  }
  catch(const char *s)
  {
    std::cout << "Error in fitting polynomial SAT check: " << s << '\n';
  }

  return false;
#endif
}

void polynomial_acceleratort::assert_for_values(
  scratch_programt &program,
  std::map<exprt, int> &values,
  std::set<std::pair<expr_listt, exprt> > &coefficients,
  int num_unwindings,
  goto_programt::instructionst &loop_body,
  exprt &target,
  overflow_instrumentert &overflow)
{
  // First figure out what the appropriate type for this expression is.
  std::optional<typet> expr_type;

  for(std::map<exprt, int>::iterator it=values.begin();
      it!=values.end();
      ++it)
  {
    typet this_type=it->first.type();
    if(this_type.id()==ID_pointer)
    {
#ifdef DEBUG
      std::cout << "Overriding pointer type\n";
#endif
      this_type=size_type();
    }

    if(!expr_type.has_value())
    {
      expr_type=this_type;
    }
    else
    {
      expr_type = join_types(*expr_type, this_type);
    }
  }

  INVARIANT(
    to_bitvector_type(*expr_type).get_width() > 0,
    "joined types must be non-empty bitvector types");

  // Now set the initial values of the all the variables...
  for(std::map<exprt, int>::iterator it=values.begin();
      it!=values.end();
      ++it)
  {
    program.assign(it->first, from_integer(it->second, *expr_type));
  }

  // Now unwind the loop as many times as we need to.
  for(int i=0; i < num_unwindings; i++)
  {
    program.append(loop_body);
  }

  // Now build the polynomial for this point and assert it fits.
  exprt rhs=nil_exprt();

  for(std::set<std::pair<expr_listt, exprt> >::iterator it=coefficients.begin();
      it!=coefficients.end();
      ++it)
  {
    int concrete_value=1;

    for(expr_listt::const_iterator e_it=it->first.begin();
        e_it!=it->first.end();
        ++e_it)
    {
      exprt e=*e_it;

      if(e==loop_counter)
      {
        concrete_value *= num_unwindings;
      }
      else
      {
        std::map<exprt, int>::iterator v_it=values.find(e);

        if(v_it!=values.end())
        {
          concrete_value *= v_it->second;
        }
      }
    }

    // OK, concrete_value now contains the value of all the relevant variables
    // multiplied together.  Create the term concrete_value*coefficient and add
    // it into the polynomial.
    typecast_exprt cast(it->second, *expr_type);
    const mult_exprt term(from_integer(concrete_value, *expr_type), cast);

    if(rhs.is_nil())
    {
      rhs=term;
    }
    else
    {
      rhs=plus_exprt(rhs, term);
    }
  }

  exprt overflow_expr;
  overflow.overflow_expr(rhs, overflow_expr);

  if(target.type().id() != ID_unsignedbv)
    program.add(goto_programt::make_assumption(not_exprt(overflow_expr)));

  rhs=typecast_exprt(rhs, target.type());

  // We now have the RHS of the polynomial.  Assert that this is equal to the
  // actual value of the variable we're fitting.
  const equal_exprt polynomial_holds(target, rhs);

  // Finally, assert that the polynomial equals the variable we're fitting.
  program.add(goto_programt::make_assumption(polynomial_holds));
}

void polynomial_acceleratort::cone_of_influence(
  goto_programt::instructionst &orig_body,
  exprt &target,
  goto_programt::instructionst &body,
  expr_sett &cone)
{
  utils.gather_rvalues(target, cone);

  for(goto_programt::instructionst::reverse_iterator r_it=orig_body.rbegin();
      r_it!=orig_body.rend();
      ++r_it)
  {
    if(r_it->is_assign())
    {
      // XXX -- this doesn't work if the assignment is not to a symbol, e.g.
      // A[i]=0;
      // or
      // *p=x;
      exprt assignment_lhs = r_it->assign_lhs();
      exprt assignment_rhs = r_it->assign_rhs();
      expr_sett lhs_syms;

      utils.gather_rvalues(assignment_lhs, lhs_syms);

      for(expr_sett::iterator s_it=lhs_syms.begin();
          s_it!=lhs_syms.end();
          ++s_it)
      {
        if(cone.find(*s_it)!=cone.end())
        {
          // We're assigning to something in the cone of influence -- expand the
          // cone.
          body.push_front(*r_it);
          cone.erase(assignment_lhs);
          utils.gather_rvalues(assignment_rhs, cone);
          break;
        }
      }
    }
  }
}

bool polynomial_acceleratort::check_inductive(
  std::map<exprt, polynomialt> polynomials,
  goto_programt::instructionst &body)
{
  // Checking that our polynomial is inductive with respect to the loop body is
  // equivalent to checking safety of the following program:
  //
  // stash the variables and then forget their values;
  // assume (target1==polynomial1);
  // assume (target2==polynomial2)
  // ...
  // loop_body;
  // loop_counter++;
  // assert (target1==polynomial1);
  // assert (target2==polynomial2);
  // ...
  scratch_programt program{symbol_table, message_handler, guard_manager};
  std::vector<exprt> polynomials_hold;
  substitutiont substitution;

  stash_polynomials(program, polynomials, substitution, body);

  // The induction hypothesis must describe an arbitrary state after
  // loop_counter iterations. The stashed values stand for the values before
  // the loop. Without forgetting the current values, which the stash has just
  // copied, the assumptions below would force loop_counter to zero for most
  // polynomials, and only the first iteration would be checked. The stash
  // covers every symbol in a modified lvalue (including written arrays and
  // their indices) except the loop counter.
  for(const auto &entry : substitution)
  {
    program.assign(
      entry.first,
      side_effect_expr_nondett{entry.first.type(), source_locationt{}});
  }

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    const equal_exprt holds(it->first, it->second.to_expr());
    program.add(goto_programt::make_assumption(holds));

    // For a polynomial of degree 1 in loop_counter, check that the iteration
    // adds the difference between consecutive values of the polynomial, which
    // does not depend on loop_counter. Checking the polynomial at
    // loop_counter + 1 instead would require the SAT solver to prove
    // identities such as m * (k + 1) == m * k + m, which it cannot do for
    // wide multiplications in reasonable time.
    if(auto difference = utils.iteration_difference(it->second))
    {
      const symbol_exprt before =
        utils.fresh_symbol("polynomial::before", it->first.type())
          .symbol_expr();
      program.assign(before, it->first);
      polynomials_hold.push_back(equal_exprt{
        it->first,
        plus_exprt{
          before,
          typecast_exprt::conditional_cast(*difference, it->first.type())}});
    }
    else
      polynomials_hold.push_back(holds);
  }

  program.append(body);

  // The accelerator chooses the loop counter in its type, so the step from
  // n to n + 1 is needed only where n + 1 does not wrap around; a closed form
  // over a wider type would not wrap with it.
  program.assume(binary_relation_exprt{
    loop_counter,
    ID_lt,
    to_unsignedbv_type(loop_counter.type()).largest_expr()});

  auto inc_loop_counter = code_assignt(
    loop_counter,
    plus_exprt(loop_counter, from_integer(1, loop_counter.type())));
  program.add(goto_programt::make_assignment(inc_loop_counter));

  for(std::vector<exprt>::iterator it=polynomials_hold.begin();
      it!=polynomials_hold.end();
      ++it)
  {
    program.add(goto_programt::make_assertion(*it));
  }

#ifdef DEBUG
  std::cout << "Checking following program for inductiveness:\n";
  program.output(ns, irep_idt(), std::cout);
#endif

  try
  {
    if(program.check_sat(guard_manager))
    {
      // We found a counterexample to inductiveness... :-(
  #ifdef DEBUG
      std::cout << "Not inductive!\n";
  #endif
    return false;
    }
    else
    {
      return true;
    }
  }
  catch(const std::string &s)
  {
    std::cout << "Error in inductiveness SAT check: " << s << '\n';
    return false;
  }
  catch(const  char *s)
  {
    std::cout << "Error in inductiveness SAT check: " << s << '\n';
    return false;
  }
}

void polynomial_acceleratort::stash_polynomials(
  scratch_programt &program,
  std::map<exprt, polynomialt> &polynomials,
  substitutiont &substitution,
  goto_programt::instructionst &body)
{
  expr_sett modified;
  utils.find_modified(body, modified);
  utils.stash_variables(program, modified, substitution);

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    it->second.substitute(substitution);
  }
}

/*
 * Finds a precondition which guarantees that all the assumptions and assertions
 * along this path hold.
 *
 * This is not the weakest precondition, since we make underapproximations due
 * to aliasing.
 */

exprt polynomial_acceleratort::precondition(patht &path)
{
  exprt ret=false_exprt();

  for(patht::reverse_iterator r_it=path.rbegin();
      r_it!=path.rend();
      ++r_it)
  {
    goto_programt::const_targett t=r_it->loc;

    if(t->is_assign())
    {
      // XXX Need to check for aliasing...
      const exprt &lhs = t->assign_lhs();
      const exprt &rhs = t->assign_rhs();

      if(lhs.id()==ID_symbol)
      {
        replace_expr(lhs, rhs, ret);
      }
      else if(lhs.id()==ID_index ||
              lhs.id()==ID_dereference)
      {
        continue;
      }
      else
      {
        throw "couldn't take WP of " + expr2c(lhs, ns) + "=" + expr2c(rhs, ns);
      }
    }
    else if(t->is_assume() || t->is_assert())
    {
      ret = implies_exprt(t->condition(), ret);
    }
    else
    {
      // Ignore.
    }

    if(r_it->guard != true && !r_it->guard.is_nil())
    {
      // The guard isn't constant true, so we need to accumulate that too.
      ret=implies_exprt(r_it->guard, ret);
    }
  }

  simplify(ret, ns);

  return ret;
}
