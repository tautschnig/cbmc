/*******************************************************************\

Module: Loop Acceleration

Author: Matt Lewis

\*******************************************************************/

/// \file
/// Loop Acceleration

#include "acceleration_utils.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/expr_iterator.h>
#include <util/find_symbols.h>
#include <util/options.h>
#include <util/prefix.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>

#include <goto-programs/goto_program.h>

#include <ansi-c/expr2c.h>

#include "cone_of_influence.h"
#include "overflow_instrumenter.h"
#include "scratch_program.h"
#include "util.h"

#include <iostream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>

void acceleration_utilst::gather_rvalues(
  const exprt &expr,
  expr_sett &rvalues)
{
  if(expr.id()==ID_symbol ||
     expr.id()==ID_index ||
     expr.id()==ID_member ||
     expr.id()==ID_dereference)
  {
    rvalues.insert(expr);
  }
  else
  {
    for(const auto &op : expr.operands())
    {
      gather_rvalues(op, rvalues);
    }
  }
}

void acceleration_utilst::find_modified(
  const goto_programt &body,
  expr_sett &modified)
{
  forall_goto_program_instructions(it, body)
    find_modified(it, modified);
}

void acceleration_utilst::find_modified(
  const goto_programt::instructionst &instructions,
  expr_sett &modified)
{
  for(goto_programt::instructionst::const_iterator
      it=instructions.begin();
      it!=instructions.end();
      ++it)
    find_modified(it, modified);
}

void acceleration_utilst::find_modified(
  const patht &path,
  expr_sett &modified)
{
  for(const auto &step : path)
    find_modified(step.loc, modified);
}

void acceleration_utilst::find_modified(
  const natural_loops_mutablet::natural_loopt &loop,
  expr_sett &modified)
{
  for(const auto &step : loop)
    find_modified(step, modified);
}

void acceleration_utilst::find_modified(
  goto_programt::const_targett t,
  expr_sett &modified)
{
  if(t->is_assign())
    modified.insert(t->assign_lhs());
}

bool acceleration_utilst::check_inductive(
  std::map<exprt, polynomialt> polynomials,
  patht &path,
  guard_managert &guard_manager)
{
  // Checking that our polynomial is inductive with respect to the loop body is
  // equivalent to checking safety of the following program:
  //
  // assume (target1==polynomial1);
  // assume (target2==polynomial2)
  // ...
  // loop_body;
  // loop_counter++;
  // assert (target1==polynomial1);
  // assert (target2==polynomial2);
  // ...
  scratch_programt program(symbol_table, message_handler, guard_manager);
  std::vector<exprt> polynomials_hold;
  substitutiont substitution;

  stash_polynomials(program, polynomials, substitution, path);

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    const equal_exprt holds(it->first, it->second.to_expr());
    program.add(goto_programt::make_assumption(holds));

    polynomials_hold.push_back(holds);
  }

  program.append_path(path);

  auto inc_loop_counter = code_assignt(
    loop_counter,
    plus_exprt(loop_counter, from_integer(1, loop_counter.type())));

  program.add(goto_programt::make_assignment(inc_loop_counter));

  ensure_no_overflows(program);

  for(const auto &p : polynomials_hold)
    program.add(goto_programt::make_assertion(p));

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
  catch (const  char *s)
  {
    std::cout << "Error in inductiveness SAT check: " << s << '\n';
    return false;
  }
}

void acceleration_utilst::stash_polynomials(
  scratch_programt &program,
  std::map<exprt, polynomialt> &polynomials,
  substitutiont &substitution,
  patht &path)
{
  expr_sett modified;

  find_modified(path, modified);
  stash_variables(program, modified, substitution);

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    it->second.substitute(substitution);
  }
}

void acceleration_utilst::stash_variables(
  scratch_programt &program,
  expr_sett modified,
  substitutiont &substitution)
{
  const symbol_exprt &loop_counter_sym = to_symbol_expr(loop_counter);

  std::set<symbol_exprt> vars;
  for(const exprt &expr : modified)
    find_symbols(expr, vars);

  vars.erase(loop_counter_sym);

  for(const symbol_exprt &orig : vars)
  {
    symbolt stashed_sym = fresh_symbol("polynomial::stash", orig.type());
    substitution[orig] = stashed_sym.symbol_expr();
    program.assign(stashed_sym.symbol_expr(), orig);
  }
}

/*
 * Finds a precondition which guarantees that all the assumptions and assertions
 * along this path hold.
 *
 * This is not the weakest precondition, since we make underapproximations due
 * to aliasing.
 */

exprt acceleration_utilst::precondition(patht &path)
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

      if(lhs.id()==ID_symbol ||
         lhs.id()==ID_index ||
         lhs.id()==ID_dereference)
      {
        replace_expr(lhs, rhs, ret);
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

  // Hack: replace array accesses with nondet.
  expr_mapt array_abstractions;
  // abstract_arrays(ret, array_abstractions);

  simplify(ret, ns);

  return ret;
}

void acceleration_utilst::abstract_arrays(
  exprt &expr,
  expr_mapt &abstractions)
{
  if(expr.id()==ID_index ||
     expr.id()==ID_dereference)
  {
    expr_mapt::iterator it=abstractions.find(expr);

    if(it==abstractions.end())
    {
      symbolt sym=fresh_symbol("accelerate::array_abstraction", expr.type());
      abstractions[expr]=sym.symbol_expr();
      expr=sym.symbol_expr();
    }
    else
    {
      expr=it->second;
    }
  }
  else
  {
    Forall_operands(it, expr)
    {
      abstract_arrays(*it, abstractions);
    }
  }
}

void acceleration_utilst::push_nondet(exprt &expr)
{
  Forall_operands(it, expr)
  {
    push_nondet(*it);
  }

  if(expr.id() == ID_not && to_not_expr(expr).op().id() == ID_nondet)
  {
    expr = side_effect_expr_nondett(expr.type(), expr.source_location());
  }
  else if(expr.id()==ID_equal ||
          expr.id()==ID_lt ||
          expr.id()==ID_gt ||
          expr.id()==ID_le ||
          expr.id()==ID_ge)
  {
    const auto &rel_expr = to_binary_relation_expr(expr);
    if(rel_expr.lhs().id() == ID_nondet || rel_expr.rhs().id() == ID_nondet)
    {
      expr = side_effect_expr_nondett(expr.type(), expr.source_location());
    }
  }
}

std::optional<exprt>
acceleration_utilst::iteration_difference(const polynomialt &polynomial)
{
  // Compute in the type that polynomialt::to_expr uses for the whole
  // polynomial, which may be wider than the types of the variables that
  // remain in the difference.
  std::optional<typet> type;
  for(const monomialt &monomial : polynomial.monomials)
  {
    for(const monomialt::termt &term : monomial.terms)
      type =
        type.has_value() ? join_types(*type, term.var.type()) : term.var.type();
  }

  if(!type.has_value())
    return from_integer(0, unsigned_poly_type());

  // Sums and products start with the first operand rather than with 0 or 1,
  // so that a constant difference is a constant: the overflow checks of the
  // monotonicity check and of the accelerator treat the addition of a
  // constant such as 2^32 - 1 as a subtraction, but would flag the
  // computation of 0 + (2^32 - 1).
  exprt difference = nil_exprt{};

  for(const monomialt &monomial : polynomial.monomials)
  {
    exprt product = from_integer(monomial.coeff, *type);
    bool has_counter = false;
    bool coefficient_only = true;

    for(const monomialt::termt &term : monomial.terms)
    {
      if(term.var == loop_counter)
      {
        if(term.exp != 1)
          return {};
        has_counter = true;
        continue;
      }

      for(unsigned int i = 0; i < term.exp; ++i)
      {
        const exprt factor = typecast_exprt::conditional_cast(term.var, *type);
        if(coefficient_only && monomial.coeff == 1)
          product = factor;
        else
          product = mult_exprt{product, factor};
        coefficient_only = false;
      }
    }

    if(!has_counter)
      continue;

    if(difference.is_nil())
      difference = product;
    else
      difference = plus_exprt{difference, product};
  }

  if(difference.is_nil())
    return from_integer(0, *type);

  return difference;
}

bool acceleration_utilst::do_assumptions(
  std::map<exprt, polynomialt> polynomials,
  patht &path,
  exprt &guard,
  guard_managert &guard_manager,
  bool allow_differences)
{
  // We want to check that if an assumption fails, the next iteration can't be
  // feasible again.  To do this we check the following program for safety:
  //
  // loop_counter=1;
  // assume(target1==polynomial1);
  // assume(target2==polynomial2);
  // ...
  // assume(precondition);
  //
  // loop_counter=*;
  // target1=polynomial1);
  // target2=polynomial2);
  // ...
  // assume(!precondition);
  //
  // loop_counter++;
  //
  // target1=polynomial1;
  // target2=polynomial2;
  // ...
  //
  // assume(no overflows in above program)
  // assert(!precondition);

  // The check below shows that the path, once infeasible, stays infeasible
  // from iteration k to k + 1, for every k at which evaluating the
  // polynomials (or the steps by their differences) does not overflow. The
  // conditions themselves are evaluated with the bit-vector semantics of the
  // program, without assuming that their arithmetic does not overflow: such
  // an overflow at an iteration between the first and the last one, at which
  // the accelerator does not check for it, would otherwise be ignored. The
  // accelerator assumes that evaluating the polynomials at the last iteration
  // does not overflow. For that to imply that no evaluation overflows at the
  // iterations in between, every polynomial must be affine in the loop
  // counter, and its part without the loop counter must be the target's
  // initial value (see is_affine_with_initial_value): then every sub-term of
  // the evaluation is affine in the iteration and in range at its first value
  // (0 or the initial value) and at the last one.
  for(const auto &p : polynomials)
  {
    if(!is_affine_with_initial_value(p.first, p.second))
      return false;
  }

  const std::map<exprt, polynomialt> original_polynomials = polynomials;
  exprt condition=precondition(path);
  scratch_programt program(symbol_table, message_handler, guard_manager);

  substitutiont substitution;
  stash_polynomials(program, polynomials, substitution, path);

  std::vector<exprt> polynomials_hold;

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    exprt lhs=it->first;
    exprt rhs=it->second.to_expr();

    polynomials_hold.push_back(equal_exprt(lhs, rhs));
  }

  program.assign(loop_counter, from_integer(0, loop_counter.type()));

  for(std::vector<exprt>::iterator it=polynomials_hold.begin();
      it!=polynomials_hold.end();
      ++it)
  {
    program.assume(*it);
  }

  program.assume(not_exprt(condition));

  program.assign(
    loop_counter,
    side_effect_expr_nondett(loop_counter.type(), source_locationt()));

  // The instructions whose arithmetic must not overflow, see above.
  std::vector<goto_programt::targett> evaluations;

  // If all polynomials have degree 1 in loop_counter, first check
  // monotonicity for an arbitrary state, from which an iteration adds the
  // difference between consecutive values of each polynomial. This is a
  // stronger property, but it avoids that the SAT solver has to relate the
  // values of polynomials such as m * k and m * (k + 1), which it cannot do
  // for wide multiplications in reasonable time. If this check fails, fall
  // back to the check for the states that the polynomials describe.
  std::map<exprt, exprt> differences;
  for(const auto &p : polynomials)
  {
    if(auto difference = iteration_difference(p.second))
      differences.emplace(p.first, *difference);
  }
  const bool use_differences =
    allow_differences && differences.size() == polynomials.size();

  for(std::map<exprt, polynomialt>::iterator p_it=polynomials.begin();
      p_it!=polynomials.end();
      ++p_it)
  {
    if(use_differences)
    {
      program.assign(
        p_it->first,
        side_effect_expr_nondett(p_it->first.type(), source_locationt()));
    }
    else
      evaluations.push_back(
        program.assign(p_it->first, p_it->second.to_expr()));
  }

  program.assume(condition);
  evaluations.push_back(program.assign(
    loop_counter,
    plus_exprt(loop_counter, from_integer(1, loop_counter.type()))));

  for(std::map<exprt, polynomialt>::iterator p_it=polynomials.begin();
      p_it!=polynomials.end();
      ++p_it)
  {
    if(use_differences)
    {
      // The accelerator also evaluates the difference, see
      // polynomial_acceleratort::accelerate.
      evaluations.push_back(program.assign(
        p_it->first,
        plus_exprt{
          p_it->first,
          typecast_exprt::conditional_cast(
            differences.at(p_it->first), p_it->first.type())}));
    }
    else
      evaluations.push_back(
        program.assign(p_it->first, p_it->second.to_expr()));
  }

  ensure_no_overflows(program, evaluations);

  program.add(goto_programt::make_assertion(condition));

  guard=not_exprt(condition);
  simplify(guard, ns);

#ifdef DEBUG
  std::cout << "Checking following program for monotonicity:\n";
  program.output(ns, irep_idt(), std::cout);
#endif

  // The query contains the path's arithmetic, including products of
  // loop-invariant values in its overflow checks, which MiniSat may not
  // solve within scratch_programt's time limit (matmul). Giving up is sound:
  // the path is then treated as not monotone and gets a quantified guard.
  bool is_monotone;

  try
  {
    is_monotone = !program.check_sat(guard_manager);
  }
  catch(const std::string &s)
  {
    std::cout << "Error in monotonicity SAT check: " << s << '\n';
    is_monotone = false;
  }
  catch(const char *s)
  {
    std::cout << "Error in monotonicity SAT check: " << s << '\n';
    is_monotone = false;
  }

  if(!is_monotone)
  {
#ifdef DEBUG
    std::cout << "Path is not monotone\n";
#endif

    if(use_differences)
      return do_assumptions(
        original_polynomials, path, guard, guard_manager, false);

    return false;
  }

#ifdef DEBUG
  std::cout << "Path is monotone\n";
#endif

  return true;
}

void acceleration_utilst::ensure_no_overflows(
  scratch_programt &program,
  const std::vector<goto_programt::targett> &instructions)
{
  const symbol_exprt overflow_var =
    fresh_symbol("polynomial::overflow", bool_typet()).symbol_expr();
  overflow_instrumentert instrumenter(program, overflow_var, symbol_table);

  program.insert_before(
    program.instructions.begin(),
    goto_programt::make_assignment(overflow_var, false_exprt{}));
  program.compute_location_numbers();

  for(const auto &instruction : instructions)
    instrumenter.add_overflow_checks(instruction);

  program.add(goto_programt::make_assumption(not_exprt{overflow_var}));
}

bool acceleration_utilst::is_affine_with_initial_value(
  const exprt &target,
  const polynomialt &polynomial) const
{
  bool has_initial_value = false;

  for(const monomialt &monomial : polynomial.monomials)
  {
    unsigned counter_exponent = 0;
    for(const monomialt::termt &term : monomial.terms)
    {
      if(term.var == loop_counter)
        counter_exponent += term.exp;
    }

    if(counter_exponent > 1)
      return false;

    if(counter_exponent == 1 || monomial.coeff == 0)
      continue;

    // The only monomial without the loop counter must be 1 * v, with v the
    // initial value of the target: the target itself or the symbol that
    // stashes its value, which has the same type.
    if(
      has_initial_value || monomial.coeff != 1 || monomial.terms.size() != 1 ||
      monomial.terms.front().var.id() != ID_symbol ||
      monomial.terms.front().var.type() != target.type() ||
      monomial.terms.front().exp != 1)
    {
      return false;
    }

    has_initial_value = true;
  }

  return has_initial_value;
}

void acceleration_utilst::ensure_no_overflows(scratch_programt &program)
{
  symbolt overflow_sym=fresh_symbol("polynomial::overflow", bool_typet());
  const exprt &overflow_var=overflow_sym.symbol_expr();
  overflow_instrumentert instrumenter(program, overflow_var, symbol_table);

  optionst checker_options;

  checker_options.set_option("signed-overflow-check", true);
  checker_options.set_option("unsigned-overflow-check", true);
  checker_options.set_option("assert-to-assume", true);
  checker_options.set_option("assumptions", true);
  checker_options.set_option("simplify", true);


#ifdef DEBUG
  time_t now=time(0);
  std::cout << "Adding overflow checks at " << now << "...\n";
#endif

  instrumenter.add_overflow_checks();
  program.add(goto_programt::make_assumption(not_exprt(overflow_var)));

  // goto_functionst::goto_functiont fn;
  // fn.body.instructions.swap(program.instructions);
  // goto_check_c(ns, checker_options, fn);
  // fn.body.instructions.swap(program.instructions);

#ifdef DEBUG
  now=time(0);
  std::cout << "Done at " << now << ".\n";
#endif
}

/// \return true if \p expr is an arithmetic operation that share_subterms
///   computes in a temporary. Conversions are left in place: a conversion
///   of a temporary or of a variable costs no more than reading a
///   temporary.
static bool is_shareable(const exprt &expr)
{
  if(!can_cast_type<bitvector_typet>(expr.type()) || expr.operands().empty())
    return false;

  return expr.id() == ID_plus || expr.id() == ID_minus ||
         expr.id() == ID_mult || expr.id() == ID_div || expr.id() == ID_mod ||
         expr.id() == ID_unary_minus;
}

/// Replaces the arithmetic sub-terms of an expression by temporaries, see
/// acceleration_utilst::share_subterms.
class subterm_sharingt
{
public:
  subterm_sharingt(acceleration_utilst &utils, goto_programt &program)
    : utils(utils), program(program)
  {
  }

  /// \return \p expr with its shareable sub-terms replaced by temporaries
  ///   that are assigned before \p before
  /// \param expr: the expression
  /// \param bound: the variables bound by the quantifiers around \p expr
  /// \param [out] reads_bound: set if \p expr reads a variable in \p bound
  ///   or contains a side effect, which make it unshareable
  /// \param before: the instruction that reads \p expr
  exprt share(
    const exprt &expr,
    const std::set<irep_idt> &bound,
    bool &reads_bound,
    goto_programt::targett before);

  /// Forget the temporaries whose sub-terms read \p identifier, which is
  /// about to change its value.
  void invalidate(const irep_idt &identifier);

  void clear()
  {
    cache.clear();
  }

protected:
  acceleration_utilst &utils;
  goto_programt &program;
  std::unordered_map<exprt, symbol_exprt, irep_hash> cache;
};

exprt subterm_sharingt::share(
  const exprt &expr,
  const std::set<irep_idt> &bound,
  bool &reads_bound,
  goto_programt::targett before)
{
  if(expr.id() == ID_symbol)
  {
    if(bound.count(to_symbol_expr(expr).identifier()) != 0)
      reads_bound = true;
    return expr;
  }

  // Each evaluation of a side effect, such as a nondet value, may give a
  // different value, so it and the terms around it stay in place.
  if(expr.id() == ID_side_effect)
  {
    reads_bound = true;
    return expr;
  }

  if(!expr.has_operands())
    return expr;

  const bool binds =
    expr.id() == ID_forall || expr.id() == ID_exists || expr.id() == ID_lambda;
  std::set<irep_idt> inner_bound;
  if(binds)
  {
    inner_bound = bound;
    for(const auto &variable : to_binding_expr(expr).variables())
      inner_bound.insert(variable.identifier());
  }

  exprt result = expr;
  bool operands_read_bound = false;
  for(exprt &op : result.operands())
    op = share(op, binds ? inner_bound : bound, operands_read_bound, before);

  // A binding expression is Boolean and never shared; it is treated as
  // reading the bound variables, which keeps everything around it in place.
  if(binds || operands_read_bound)
  {
    reads_bound = true;
    return result;
  }

  if(!is_shareable(result))
    return result;

  const auto cached = cache.find(result);
  if(cached != cache.end())
    return cached->second;

  const symbol_exprt temporary =
    utils.fresh_symbol("polynomial::shared", result.type()).symbol_expr();
  program.insert_before(
    before,
    goto_programt::make_assignment(
      temporary, result, before->source_location()));
  cache.emplace(result, temporary);
  return temporary;
}

void subterm_sharingt::invalidate(const irep_idt &identifier)
{
  for(auto it = cache.begin(); it != cache.end();)
  {
    if(has_symbol_expr(it->first, identifier, false))
      it = cache.erase(it);
    else
      ++it;
  }
}

bool acceleration_utilst::is_shared_temporary(const irep_idt &identifier)
{
  return has_prefix(id2string(identifier), "polynomial::shared_");
}

void acceleration_utilst::share_subterms(goto_programt &program)
{
  subterm_sharingt sharing{*this, program};
  const std::set<irep_idt> none;

  for(auto it = program.instructions.begin(); it != program.instructions.end();
      ++it)
  {
    bool reads_bound = false;
    if(it->is_assign())
    {
      it->assign_rhs_nonconst() =
        sharing.share(it->assign_rhs(), none, reads_bound, it);

      // The variable that the assignment changes, if it is a symbol or an
      // element or component of one.
      exprt lhs = it->assign_lhs();
      while(lhs.id() == ID_index || lhs.id() == ID_member)
        lhs = to_multi_ary_expr(lhs).op0();
      if(lhs.id() == ID_symbol)
        sharing.invalidate(to_symbol_expr(lhs).identifier());
      else
        sharing.clear();
    }
    else if(it->is_assume() || it->is_assert())
    {
      it->condition_nonconst() =
        sharing.share(it->condition(), none, reads_bound, it);
    }
    else if(it->is_decl() || it->is_dead())
    {
      sharing.invalidate(
        it->is_decl() ? it->decl_symbol().identifier()
                      : it->dead_symbol().identifier());
    }
    else if(!it->is_skip() && !it->is_location())
      sharing.clear();
  }
}

acceleration_utilst::expr_pairst acceleration_utilst::gather_array_assignments(
  goto_programt::instructionst &loop_body,
  expr_sett &arrays_written)
{
  expr_pairst assignments;

  for(goto_programt::instructionst::reverse_iterator r_it=loop_body.rbegin();
      r_it!=loop_body.rend();
      ++r_it)
  {
    if(r_it->is_assign())
    {
      // Is this an array assignment?
      exprt assignment_lhs = r_it->assign_lhs();
      exprt assignment_rhs = r_it->assign_rhs();

      if(assignment_lhs.id() == ID_index)
      {
        // This is an array assignment -- accumulate it in our list.
        assignments.push_back(std::make_pair(assignment_lhs, assignment_rhs));

        // Also add this array to the set of arrays written to.
        index_exprt index_expr = to_index_expr(assignment_lhs);
        arrays_written.insert(index_expr.array());
      }
      else
      {
        // This is a regular assignment.  Do weakest precondition on all our
        // array expressions with respect to this assignment.
        for(expr_pairst::iterator a_it=assignments.begin();
            a_it!=assignments.end();
            ++a_it)
        {
          replace_expr(assignment_lhs, assignment_rhs, a_it->first);
          replace_expr(assignment_lhs, assignment_rhs, a_it->second);
        }
      }
    }
  }

  return assignments;
}

bool acceleration_utilst::do_arrays(
  goto_programt::instructionst &loop_body,
  std::map<exprt, polynomialt> &polynomials,
  substitutiont &substitution,
  scratch_programt &program)
{
#ifdef DEBUG
  std::cout << "Doing arrays...\n";
#endif

  expr_sett arrays_written;
  expr_pairst array_assignments;

  array_assignments=gather_array_assignments(loop_body, arrays_written);

#ifdef DEBUG
  std::cout << "Found " << array_assignments.size()
            << " array assignments\n";
#endif

  if(array_assignments.empty())
  {
    // The loop doesn't write to any arrays.  We're done!
    return true;
  }

  polynomial_array_assignmentst poly_assignments;
  polynomialst nondet_indices;

  if(!array_assignments2polys(
      array_assignments, polynomials, poly_assignments, nondet_indices))
  {
    // We weren't able to model some array assignment.  That means we need to
    // bail out altogether :-(
#ifdef DEBUG
    std::cout << "Couldn't model an array assignment :-(\n";
#endif
    return false;
  }

  // First make all written-to arrays nondeterministic.
  for(expr_sett::iterator it=arrays_written.begin();
      it!=arrays_written.end();
      ++it)
  {
    program.assign(
      *it, side_effect_expr_nondett(it->type(), source_locationt()));
  }

  // Now add in all the effects of this loop on the arrays.
  exprt::operandst array_operands;

  for(polynomial_array_assignmentst::iterator it=poly_assignments.begin();
      it!=poly_assignments.end();
      ++it)
  {
    polynomialt stashed_index=it->index;
    polynomialt stashed_value=it->value;

    stashed_index.substitute(substitution);
    stashed_value.substitute(substitution);

    array_operands.push_back(equal_exprt(
            index_exprt(it->array, stashed_index.to_expr()),
            stashed_value.to_expr()));
  }

  exprt arrays_expr=conjunction(array_operands);

  symbolt k_sym=fresh_symbol("polynomial::k", unsigned_poly_type());
  const symbol_exprt k = k_sym.symbol_expr();

  const and_exprt k_bound(
    binary_relation_exprt(from_integer(0, k.type()), ID_le, k),
    binary_relation_exprt(k, ID_lt, loop_counter));
  replace_expr(loop_counter, k, arrays_expr);

  implies_exprt implies(k_bound, arrays_expr);

  const forall_exprt forall(k, implies);
  program.assume(forall);

  // Now have to encode that the array doesn't change at indices we didn't
  // touch.
  for(expr_sett::iterator a_it=arrays_written.begin();
      a_it!=arrays_written.end();
      ++a_it)
  {
    exprt array=*a_it;
    exprt old_array=substitution[array];
    std::vector<polynomialt> indices;
    bool nonlinear_index=false;

    for(polynomial_array_assignmentst::iterator it=poly_assignments.begin();
        it!=poly_assignments.end();
        ++it)
    {
      if(it->array==array)
      {
        polynomialt index=it->index;
        index.substitute(substitution);
        indices.push_back(index);

        if(index.max_degree(loop_counter) > 1 ||
           (index.coeff(loop_counter)!=1 && index.coeff(loop_counter)!=-1))
        {
#ifdef DEBUG
          std::cout << expr2c(index.to_expr(), ns) << " is nonlinear\n";
#endif
          nonlinear_index=true;
        }
      }
    }

    exprt idx_never_touched=nil_exprt();
    symbolt idx_sym=fresh_symbol("polynomial::idx", signed_poly_type());
    const symbol_exprt idx = idx_sym.symbol_expr();

    // Optimization: if all the assignments to a particular array A are of the
    // form:
    // A[loop_counter + e]=f
    // where e does not contain loop_counter, we don't need quantifier
    // alternation to encode the non-changedness.  We can get away
    // with the expression:
    // forall k; k < e || k > loop_counter+e => A[k]=old_A[k]

    if(!nonlinear_index)
    {
      polynomialt pos_eliminator, neg_eliminator;

      neg_eliminator.from_expr(loop_counter);
      pos_eliminator=neg_eliminator;
      pos_eliminator.mult(-1);

      exprt::operandst unchanged_operands;

      for(std::vector<polynomialt>::iterator it=indices.begin();
           it!=indices.end();
           ++it)
      {
        polynomialt index=*it;
        exprt max_idx, min_idx;

        if(index.coeff(loop_counter)==1)
        {
          max_idx=
            minus_exprt(
              index.to_expr(),
              from_integer(1, index.to_expr().type()));
          index.add(pos_eliminator);
          min_idx=index.to_expr();
        }
        else if(index.coeff(loop_counter)==-1)
        {
          min_idx=
            plus_exprt(
              index.to_expr(),
              from_integer(1, index.to_expr().type()));
          index.add(neg_eliminator);
          max_idx=index.to_expr();
        }
        else
        {
          UNREACHABLE;
        }

        or_exprt unchanged_by_this_one(
          binary_relation_exprt(idx, ID_lt, min_idx),
          binary_relation_exprt(idx, ID_gt, max_idx));
        unchanged_operands.push_back(unchanged_by_this_one);
      }

      idx_never_touched=conjunction(unchanged_operands);
    }
    else
    {
      // The vector `indices' now contains all of the indices written
      // to for the current array, each with the free variable
      // loop_counter.  Now let's build an expression saying that the
      // fresh variable idx is none of these indices.
      exprt::operandst idx_touched_operands;

      for(std::vector<polynomialt>::iterator it=indices.begin();
          it!=indices.end();
          ++it)
      {
        idx_touched_operands.push_back(
          not_exprt(equal_exprt(idx, it->to_expr())));
      }

      exprt idx_not_touched=conjunction(idx_touched_operands);

      // OK, we have an expression saying idx is not touched by the
      // loop_counter'th iteration.  Let's quantify that to say that
      // idx is not touched at all.
      symbolt l_sym=fresh_symbol("polynomial::l", signed_poly_type());
      exprt l=l_sym.symbol_expr();

      replace_expr(loop_counter, l, idx_not_touched);

      // 0 < l <= loop_counter => idx_not_touched
      and_exprt l_bound(
        binary_relation_exprt(from_integer(0, l.type()), ID_lt, l),
        binary_relation_exprt(l, ID_le, loop_counter));
      implies_exprt idx_not_touched_bound(l_bound, idx_not_touched);

      idx_never_touched=exprt(ID_forall);
      idx_never_touched.type()=bool_typet();
      idx_never_touched.copy_to_operands(l);
      idx_never_touched.copy_to_operands(idx_not_touched_bound);
    }

    // We now have an expression saying idx is never touched.  It is the
    // following:
    // forall l . 0 < l <= loop_counter => idx!=index_1 && ... && idx!=index_N
    //
    // Now let's build an expression saying that such an idx doesn't get
    // updated by this loop, i.e.
    // idx_never_touched => A[idx]==A_old[idx]
    equal_exprt value_unchanged(
      index_exprt(array, idx), index_exprt(old_array, idx));
    implies_exprt idx_unchanged(idx_never_touched, value_unchanged);

    // Cool.  Finally, we want to quantify over idx to say that every idx that
    // is never touched has its value unchanged.  So our expression is:
    // forall idx . idx_never_touched => A[idx]==A_old[idx]
    const forall_exprt array_unchanged(idx, idx_unchanged);

    // And we're done!
    program.assume(array_unchanged);
  }

  return true;
}

bool acceleration_utilst::array_assignments2polys(
  expr_pairst &array_assignments,
  std::map<exprt, polynomialt> &polynomials,
  polynomial_array_assignmentst &array_polynomials,
  polynomialst &nondet_indices)
{
  for(expr_pairst::iterator it=array_assignments.begin();
      it!=array_assignments.end();
      ++it)
  {
    polynomial_array_assignmentt poly_assignment;
    index_exprt index_expr=to_index_expr(it->first);

    poly_assignment.array=index_expr.array();

    if(!expr2poly(index_expr.index(), polynomials, poly_assignment.index))
    {
      // Couldn't convert the index -- bail out.
#ifdef DEBUG
      std::cout << "Couldn't convert index: "
                << expr2c(index_expr.index(), ns) << '\n';
#endif
      return false;
    }

#ifdef DEBUG
    std::cout << "Converted index to: "
              << expr2c(poly_assignment.index.to_expr(), ns)
              << '\n';
#endif

    if(it->second.id()==ID_nondet)
    {
      nondet_indices.push_back(poly_assignment.index);
    }
    else if(!expr2poly(it->second, polynomials, poly_assignment.value))
    {
      // Couldn't conver the RHS -- bail out.
#ifdef DEBUG
      std::cout << "Couldn't convert RHS: " << expr2c(it->second, ns)
                << '\n';
#endif
      return false;
    }
    else
    {
#ifdef DEBUG
      std::cout << "Converted RHS to: "
                << expr2c(poly_assignment.value.to_expr(), ns)
                << '\n';
#endif

      array_polynomials.push_back(poly_assignment);
    }
  }

  return true;
}

bool acceleration_utilst::expr2poly(
  exprt &expr,
  std::map<exprt, polynomialt> &polynomials,
  polynomialt &poly)
{
  exprt subbed_expr=expr;

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    replace_expr(it->first, it->second.to_expr(), subbed_expr);
  }

#ifdef DEBUG
  std::cout << "expr2poly(" << expr2c(subbed_expr, ns) << ")\n";
#endif

  try
  {
    poly.from_expr(subbed_expr);
  }
  catch(...)
  {
    return false;
  }

  return true;
}

namespace
{
/// An expression of the form `sum of coefficient * atom + constant`
struct linear_formt
{
  std::map<exprt, mp_integer> coefficients;
  mp_integer constant = 0;

  mp_integer coefficient(const exprt &atom) const
  {
    const auto it = coefficients.find(atom);
    return it == coefficients.end() ? mp_integer{0} : it->second;
  }

  void add(const linear_formt &other, const mp_integer &factor)
  {
    for(const auto &entry : other.coefficients)
      coefficients[entry.first] += factor * entry.second;
    constant += factor * other.constant;
  }
};

/// How a read of an array element relates to the element that the path
/// writes, see acceleration_utilst::check_array_reads
enum class array_readt
{
  /// no earlier iteration writes the element
  INITIAL,
  /// the element that the iteration writes
  SAME,
  /// the element that an earlier iteration wrote
  WRITTEN,
  /// the relation is not known
  UNKNOWN
};
} // namespace

/// \return \p expr as a linear form over its maximal non-arithmetic
///   sub-expressions, or an empty optional for products of non-constants.
///   Type casts are ignored, and an unsigned constant c >= 2^(w-1) that is
///   added is read as the subtraction of 2^w - c, as the overflow checks of
///   the path do (overflow_instrumentert). Both are right where the index
///   arithmetic does not wrap around, which assign_array assumes as well.
static std::optional<linear_formt> linear_form(const exprt &expr)
{
  linear_formt result;

  if(expr.is_constant())
  {
    const auto value = numeric_cast<mp_integer>(to_constant_expr(expr));
    if(!value.has_value())
      return {};
    result.constant = *value;
    return result;
  }

  if(expr.id() == ID_typecast)
    return linear_form(to_typecast_expr(expr).op());

  if(expr.id() == ID_unary_minus)
  {
    const auto op = linear_form(to_unary_minus_expr(expr).op());
    if(!op.has_value())
      return {};
    result.add(*op, -1);
    return result;
  }

  if(expr.id() == ID_plus || expr.id() == ID_minus)
  {
    bool first = true;
    for(const exprt &op : expr.operands())
    {
      auto form = linear_form(op);
      if(!form.has_value())
        return {};
      if(
        op.is_constant() && op.type().id() == ID_unsignedbv &&
        form->constant >=
          power(2, to_unsignedbv_type(op.type()).get_width() - 1))
      {
        form->constant -= power(2, to_unsignedbv_type(op.type()).get_width());
      }
      result.add(*form, expr.id() == ID_minus && !first ? -1 : 1);
      first = false;
    }
    return result;
  }

  if(expr.id() == ID_mult)
  {
    mp_integer factor{1};
    std::optional<linear_formt> variable;
    for(const exprt &op : expr.operands())
    {
      auto form = linear_form(op);
      if(!form.has_value())
        return {};
      if(form->coefficients.empty())
        factor *= form->constant;
      else if(variable.has_value())
        return {};
      else
        variable = std::move(form);
    }
    if(variable.has_value())
      result.add(*variable, factor);
    else
      result.constant = factor;
    return result;
  }

  result.coefficients[expr] = 1;
  return result;
}

/// Classify the read of \p read_index against the write of \p write_index,
/// both in terms of the state at the start of iteration \p loop_counter.
static array_readt classify_array_read(
  const exprt &read_index,
  const exprt &write_index,
  const exprt &loop_counter)
{
  const auto read = linear_form(read_index);
  const auto write = linear_form(write_index);
  if(!read.has_value() || !write.has_value())
    return array_readt::UNKNOWN;

  const mp_integer stride = write->coefficient(loop_counter);
  if(stride == 0)
    return array_readt::UNKNOWN;

  // The indices must differ by a constant, which needs equal coefficients,
  // including the stride.
  for(const auto &entry : read->coefficients)
  {
    if(entry.second != write->coefficient(entry.first))
      return array_readt::UNKNOWN;
  }
  for(const auto &entry : write->coefficients)
  {
    if(entry.second != read->coefficient(entry.first))
      return array_readt::UNKNOWN;
  }

  // read(k) = write(k) + difference = write(k + difference / stride)
  const mp_integer difference = read->constant - write->constant;
  if(difference == 0)
    return array_readt::SAME;
  if(difference % stride != 0 || difference / stride > 0)
    return array_readt::INITIAL;
  return array_readt::WRITTEN;
}

bool acceleration_utilst::check_array_reads(
  const patht &path,
  std::map<exprt, polynomialt> &polynomials,
  const expr_sett &nonrecursive,
  std::map<exprt, exprt> &write_indices,
  bool &reads_written_values)
{
  struct accesst
  {
    exprt raw;
    exprt index;
    exprt value;
    std::size_t position;
    bool in_condition;
  };

  // The state at each point of the path, over the state at the start of the
  // iteration, as in do_nonrecursive.
  replace_mapt state;
  for(auto &entry : polynomials)
    state[entry.first] = entry.second.to_expr();
  for(const exprt &var : nonrecursive)
    state[var] = var;

  std::vector<std::pair<exprt, accesst>> reads;
  std::map<exprt, accesst> writes;
  expr_sett assigned_as_whole;
  std::vector<std::set<irep_idt>> assigned;

  const auto collect_reads =
    [&state, &reads](const exprt &expr, std::size_t position, bool condition)
  {
    for(auto it = expr.depth_begin(), end = expr.depth_end(); it != end; ++it)
    {
      if(it->id() != ID_index)
        continue;
      const index_exprt &read = to_index_expr(*it);
      exprt index = read.index();
      replace_expr(state, index);
      reads.emplace_back(
        read.array(), accesst{read, index, nil_exprt{}, position, condition});
    }
  };

  std::size_t position = 0;
  for(const path_nodet &node : path)
  {
    const goto_programt::instructiont &instruction = *node.loc;
    assigned.emplace_back();

    if(node.guard.is_not_nil() && !node.guard.is_true())
      collect_reads(node.guard, position, true);

    if(instruction.is_assume() || instruction.is_assert())
      collect_reads(instruction.condition(), position, true);
    else if(instruction.is_assign())
    {
      const exprt &lhs = instruction.assign_lhs();
      exprt rhs = instruction.assign_rhs();
      collect_reads(rhs, position, false);
      replace_expr(state, rhs);

      if(lhs.id() == ID_index)
      {
        const index_exprt &write = to_index_expr(lhs);
        collect_reads(write.index(), position, false);
        exprt index = write.index();
        replace_expr(state, index);
        if(!writes
              .emplace(write.array(), accesst{lhs, index, rhs, position, false})
              .second)
        {
          // written twice, which do_nonrecursive does not support either
          return false;
        }
      }
      else if(lhs.id() == ID_symbol)
      {
        if(lhs.type().id() == ID_array)
          assigned_as_whole.insert(lhs);
        state[lhs] = rhs;
        assigned.back().insert(to_symbol_expr(lhs).identifier());
      }
    }

    ++position;
  }

  for(const auto &entry : reads)
  {
    const exprt &array = entry.first;
    const accesst &read = entry.second;

    if(assigned_as_whole.count(array) != 0)
      return false;

    const auto write_it = writes.find(array);
    if(write_it == writes.end())
      continue;
    const accesst &write = write_it->second;

    switch(classify_array_read(read.index, write.index, loop_counter))
    {
    case array_readt::INITIAL:
      break;

    case array_readt::SAME:
    {
      // The element still holds its value from before the loop, unless the
      // iteration has already written it. The path condition is computed
      // backwards, replacing reads of the written element by the written
      // value if they are syntactically equal and the index has not changed
      // in between.
      if(read.position <= write.position)
        break;
      if(!read.in_condition || read.raw != write.raw)
        return false;
      const find_symbols_sett index_symbols =
        find_symbol_identifiers(to_index_expr(write.raw).index());
      for(std::size_t p = write.position + 1; p <= read.position; ++p)
      {
        for(const irep_idt &identifier : assigned[p])
        {
          if(index_symbols.count(identifier) != 0)
            return false;
        }
      }
      break;
    }

    case array_readt::WRITTEN:
      if(!read.in_condition)
        return false;
      reads_written_values = true;
      break;

    case array_readt::UNKNOWN:
      return false;
    }

    write_indices.emplace(array, write.index);
  }

  return true;
}

bool acceleration_utilst::read_initial_values(
  const std::map<exprt, exprt> &write_indices,
  const substitutiont &stashed,
  exprt &condition)
{
  for(auto it = condition.depth_begin(), end = condition.depth_end(); it != end;
      ++it)
  {
    if(it->id() != ID_index)
      continue;

    const index_exprt &read = to_index_expr(*it);
    const auto write_it = write_indices.find(read.array());
    if(write_it == write_indices.end())
      continue;

    const auto stash_it = stashed.find(read.array());
    if(stash_it == stashed.end())
      return false;

    switch(classify_array_read(read.index(), write_it->second, loop_counter))
    {
    case array_readt::INITIAL:
    case array_readt::SAME:
      to_index_expr(it.mutate()).array() = stash_it->second;
      break;
    case array_readt::WRITTEN:
      break;
    case array_readt::UNKNOWN:
      return false;
    }
  }

  return true;
}

bool acceleration_utilst::do_nonrecursive(
  goto_programt::instructionst &body,
  std::map<exprt, polynomialt> &polynomials,
  substitutiont &substitution,
  expr_sett &nonrecursive,
  scratch_programt &program,
  const replace_mapt &per_iteration,
  const std::map<exprt, exprt> &write_indices)
{
  // We have some variables that are defined non-recursively -- that
  // is to say, their value at the end of a loop iteration does not
  // depend on their value at the previous iteration.  We can solve
  // for these variables by just forward simulating the path and
  // taking the expressions we get at the end.
  replace_mapt state;
  std::unordered_set<index_exprt, irep_hash> array_writes;
  expr_sett arrays_written;
  expr_sett arrays_read;

  for(std::map<exprt, polynomialt>::iterator it=polynomials.begin();
      it!=polynomials.end();
      ++it)
  {
    const exprt &var=it->first;
    polynomialt poly=it->second;
    poly.substitute(substitution);
    exprt e=poly.to_expr();

#if 0
    replace_expr(
      loop_counter,
      minus_exprt(loop_counter, from_integer(1, loop_counter.type())),
      e);
#endif

    state[var]=e;
  }

  // Nonrecursive variables that have not yet been assigned on the path hold
  // their value from the previous iteration, but the forward simulation below
  // only knows their value before the loop.
  std::set<irep_idt> not_yet_assigned;

  for(expr_sett::iterator it=nonrecursive.begin();
      it!=nonrecursive.end();
      ++it)
  {
    exprt e=*it;
    state[e]=e;

    if(e.id() == ID_symbol)
      not_yet_assigned.insert(to_symbol_expr(e).identifier());
  }

  for(goto_programt::instructionst::iterator it=body.begin();
      it!=body.end();
      ++it)
  {
    if(it->is_assign())
    {
      exprt lhs = it->assign_lhs();
      exprt rhs = it->assign_rhs();

      for(const irep_idt &identifier : not_yet_assigned)
      {
        if(
          has_symbol_expr(rhs, identifier, false) ||
          (lhs.id() == ID_index &&
           has_symbol_expr(to_index_expr(lhs).index(), identifier, false)))
        {
#ifdef DEBUG
          std::cout << "Bailing out on nonrecursive variable read before "
                    << "it is written: " << identifier << '\n';
#endif
          return false;
        }
      }

      if(lhs.id() == ID_symbol)
        not_yet_assigned.erase(to_symbol_expr(lhs).identifier());

      if(lhs.id()==ID_dereference)
      {
        // Not handling pointer dereferences yet...
#ifdef DEBUG
        std::cout << "Bailing out on write-through-pointer\n";
#endif
        return false;
      }

      if(lhs.id()==ID_index)
      {
        auto &lhs_index_expr = to_index_expr(lhs);
        replace_expr(state, lhs_index_expr.index());
        array_writes.insert(lhs_index_expr);

        if(arrays_written.find(lhs_index_expr.array()) != arrays_written.end())
        {
          // We've written to this array before -- be conservative and bail
          // out now.
#ifdef DEBUG
          std::cout << "Bailing out on array written to twice in loop: "
                    << expr2c(lhs_index_expr.array(), ns) << '\n';
#endif
          return false;
        }

        arrays_written.insert(lhs_index_expr.array());
      }

      replace_expr(state, rhs);
      state[lhs]=rhs;

      gather_array_accesses(rhs, arrays_read);
    }
  }

  // Be conservative: if we read and write from the same array, bail out.
  for(expr_sett::iterator it=arrays_written.begin();
      it!=arrays_written.end();
      ++it)
  {
    if(
      arrays_read.find(*it) != arrays_read.end() &&
      write_indices.find(*it) == write_indices.end())
    {
#ifdef DEBUG
      std::cout << "Bailing out on array read and written on same path\n";
#endif
      return false;
    }
  }

  for(expr_sett::iterator it=nonrecursive.begin();
      it!=nonrecursive.end();
      ++it)
  {
    // The temporaries of an inner accelerator are only read inside it, after
    // it assigns them, so their values after this accelerator do not matter.
    if(
      it->id() == ID_symbol &&
      is_shared_temporary(to_symbol_expr(*it).identifier()))
    {
      continue;
    }

    if(it->id()==ID_symbol)
    {
      // The state describes the path executed at the start of iteration
      // loop_counter, counting from zero, as is needed for the array writes
      // below. The values after the last iteration are those assigned in
      // iteration loop_counter - 1.
      exprt val = state[*it];
      replace_expr(per_iteration, val);
      replace_expr(
        loop_counter,
        minus_exprt(loop_counter, from_integer(1, loop_counter.type())),
        val);
      program.assign(*it, val);

#ifdef DEBUG
      std::cout << "Fitted nonrecursive: " << expr2c(*it, ns) << "=" <<
        expr2c(val, ns) << '\n';
#endif
    }
  }

  for(const auto &write : array_writes)
  {
    const auto &lhs = write;
    exprt rhs = state[write];
    replace_expr(per_iteration, rhs);
    // The values before the loop, see check_array_reads. The written arrays
    // are assigned one after the other below.
    for(const auto &entry : write_indices)
    {
      const auto stash_it = substitution.find(entry.first);
      if(stash_it == substitution.end())
        return false;
      replace_expr(entry.first, stash_it->second, rhs);
    }

    if(!assign_array(lhs, rhs, program))
    {
#ifdef DEBUG
      std::cout << "Failed to assign a nonrecursive array: " <<
        expr2c(lhs, ns) << "=" << expr2c(rhs, ns) << '\n';
#endif
      return false;
    }
  }

  return true;
}

bool acceleration_utilst::assign_array(
  const index_exprt &lhs,
  const exprt &rhs,
  scratch_programt &program)
{
#ifdef DEBUG
  std::cout << "Modelling array assignment " << expr2c(lhs, ns) << "=" <<
    expr2c(rhs, ns) << '\n';
#endif

  if(lhs.id()==ID_dereference)
  {
    // Don't handle writes through pointers for now...
#ifdef DEBUG
    std::cout << "Bailing out on write-through-pointer\n";
#endif
    return false;
  }

  // We handle N iterations of the array write:
  //
  //  A[i]=e
  //
  // by the following sequence:
  //
  //  A'=nondet()
  //  assume(forall 0 <= k < N . A'[i(k/loop_counter)]=e(k/loop_counter));
  //  assume(forall j . notwritten(j) ==> A'[j]=A[j]);
  //  A=A'

  const exprt &arr=lhs.op0();
  exprt idx=lhs.op1();

  if(arr.type().id() != ID_array)
  {
#ifdef DEBUG
    std::cout << "Bailing out on write to a vector\n";
#endif
    return false;
  }

  const exprt &fresh_array =
    fresh_symbol("polynomial::array", arr.type()).symbol_expr();

  // First make the fresh nondet array.
  program.assign(
    fresh_array, side_effect_expr_nondett(arr.type(), lhs.source_location()));

  // Then assume that the fresh array has the appropriate values at the indices
  // the loop updated. The right-hand side may read the array before the loop,
  // see check_array_reads.
  equal_exprt changed{index_exprt{fresh_array, idx}, rhs};

  symbolt k_sym=fresh_symbol("polynomial::k", unsigned_poly_type());
  const symbol_exprt k = k_sym.symbol_expr();

  const and_exprt k_bound(
    binary_relation_exprt(from_integer(0, k.type()), ID_le, k),
    binary_relation_exprt(k, ID_lt, loop_counter));
  replace_expr(loop_counter, k, changed);

  implies_exprt implies(k_bound, changed);

  forall_exprt forall(k, implies);
  program.assume(forall);

  // Now let's ensure that the array did not change at the indices we
  // didn't touch.
#ifdef DEBUG
  std::cout << "Trying to polynomialize " << expr2c(idx, ns) << '\n';
#endif

  polynomialt poly;

  try
  {
    if(idx.id()==ID_pointer_offset)
    {
      poly.from_expr(to_pointer_offset_expr(idx).pointer());
    }
    else
    {
      poly.from_expr(idx);
    }
  }
  catch(...)
  {
    // idx is probably nonlinear... bail out.
#ifdef DEBUG
    std::cout << "Failed to polynomialize\n";
#endif
    return false;
  }

  if(poly.max_degree(loop_counter) > 1)
  {
    // The index expression is nonlinear, e.g. it's something like:
    //
    //  A[x*loop_counter]=0;
    //
    // where x changes inside the loop.  Modelling this requires quantifier
    // alternation, and that's too expensive.  Bail out.
#ifdef DEBUG
    std::cout << "Bailing out on nonlinear index: "
              << expr2c(idx, ns) << '\n';
#endif
    return false;
  }

  int stride = poly.coeff(loop_counter);

  if(stride==0)
  {
    // The index we write to doesn't depend on the loop counter....
    // We could optimise for this, but I suspect it's not going to
    // happen to much so just bail out.
#ifdef DEBUG
    std::cout << "Bailing out on write to constant array index: " <<
      expr2c(idx, ns) << '\n';
#endif
    return false;
  }

  // The loop writes to the indices idx(k) for 0 <= k < loop_counter, i.e., to
  // first, first + stride, ..., excluding last = idx(loop_counter). The array
  // is unchanged at all other indices j:
  //
  //  forall j . !(first <= j < last && (j - first) % stride == 0)
  //               ==> A'[j]==A[j]
  //
  // for stride > 0, and likewise with last < j <= first for stride < 0. The
  // quantifier ranges over the indices themselves, rather than over k, using
  // the index type of the array.
  const typet &index_type = to_array_type(arr.type()).index_type();
  exprt first = idx;
  replace_expr(loop_counter, from_integer(0, loop_counter.type()), first);
  first = typecast_exprt::conditional_cast(
    simplify_expr(std::move(first), ns), index_type);
  const exprt last = typecast_exprt::conditional_cast(idx, index_type);

  const symbol_exprt j =
    fresh_symbol("polynomial::j", index_type).symbol_expr();

  exprt touched;
  if(stride > 0)
  {
    touched = and_exprt{
      binary_relation_exprt{first, ID_le, j},
      binary_relation_exprt{j, ID_lt, last}};
  }
  else
  {
    touched = and_exprt{
      binary_relation_exprt{last, ID_lt, j},
      binary_relation_exprt{j, ID_le, first}};
  }

  if(stride != 1 && stride != -1)
  {
    // A more complex case -- our assignment is:
    //
    //  A[c + s*loop_counter]=e;
    //
    // where c and s are constants, and only every s-th index is written.
    touched = and_exprt{
      touched,
      equal_exprt{
        mod_exprt{
          minus_exprt{j, first},
          from_integer(stride > 0 ? stride : -stride, index_type)},
        from_integer(0, index_type)}};
  }

  // OK now do the assumption.
  const equal_exprt idx_unchanged{
    index_exprt{fresh_array, j}, index_exprt{arr, j}};

  program.assume(
    forall_exprt{j, implies_exprt{not_exprt{touched}, idx_unchanged}});

  // Finally, assign the array to the fresh one we've just build.
  program.assign(arr, fresh_array);

  return true;
}

void acceleration_utilst::gather_array_accesses(
  const exprt &e,
  expr_sett &arrays)
{
  if(e.id() == ID_index)
  {
    arrays.insert(to_index_expr(e).array());
  }
  else if(e.id() == ID_dereference)
  {
    arrays.insert(to_dereference_expr(e).pointer());
  }

  for(const auto &op : e.operands())
  {
    gather_array_accesses(op, arrays);
  }
}

void acceleration_utilst::extract_polynomial(
  scratch_programt &program,
  std::set<std::pair<expr_listt, exprt> > &coefficients,
  polynomialt &polynomial)
{
  for(std::set<std::pair<expr_listt, exprt> >::iterator it=coefficients.begin();
      it!=coefficients.end();
      ++it)
  {
    monomialt monomial;
    expr_listt terms=it->first;
    exprt coefficient=it->second;
    constant_exprt concrete_term=to_constant_expr(program.eval(coefficient));
    std::map<exprt, int> degrees;

    mp_integer mp = bvrep2integer(
      concrete_term.get_value(),
      to_bitvector_type(concrete_term.type()).get_width(),
      true);
    monomial.coeff = numeric_cast_v<int>(mp);

    if(monomial.coeff==0)
    {
      continue;
    }

    for(const auto &term : terms)
    {
      if(degrees.find(term)!=degrees.end())
      {
        degrees[term]++;
      }
      else
      {
        degrees[term]=1;
      }
    }

    for(std::map<exprt, int>::iterator it=degrees.begin();
        it!=degrees.end();
        ++it)
    {
      monomialt::termt term;
      term.var=it->first;
      term.exp=it->second;
      monomial.terms.push_back(term);
    }

    polynomial.monomials.push_back(monomial);
  }
}

symbolt acceleration_utilst::fresh_symbol(std::string base, typet type)
{
  static int num_symbols=0;

  std::string name=base + "_" + std::to_string(num_symbols++);
  symbolt ret{name, std::move(type), ID_C};
  ret.module="scratch";
  ret.base_name=name;
  ret.pretty_name=name;

  symbol_table.add(ret);

  return ret;
}
