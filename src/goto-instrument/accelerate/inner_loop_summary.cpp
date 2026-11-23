/*******************************************************************\

Module: Loop Acceleration

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Summaries of accelerated inner loops for accelerating enclosing loops

#include "inner_loop_summary.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/prefix.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <list>
#include <set>

/// \return true if \p instruction assigns a nondeterministic value to the
///   loop counter of an accelerator
static bool
is_loop_counter_choice(const goto_programt::instructiont &instruction)
{
  if(!instruction.is_assign() || instruction.assign_lhs().id() != ID_symbol)
    return false;

  const exprt &rhs = instruction.assign_rhs();
  return rhs.id() == ID_side_effect &&
         to_side_effect_expr(rhs).get_statement() == ID_nondet &&
         has_prefix(
           id2string(to_symbol_expr(instruction.assign_lhs()).identifier()),
           "polynomial::loop_counter");
}

/// Symbolic forward simulation of straight-line assignments. Variables whose
/// value is unknown after the simulation, because they were assigned through
/// an array index, a pointer or a nondeterministic value, are recorded as
/// clobbered.
class forward_statet
{
public:
  void assign(const exprt &lhs, exprt rhs)
  {
    if(lhs.id() == ID_symbol && !has_subexpr(rhs, ID_side_effect))
    {
      replace_expr(values, rhs);
      values[lhs] = rhs;
      clobbered.erase(lhs);
      return;
    }

    exprt root = lhs;
    while(root.id() == ID_index || root.id() == ID_member)
    {
      exprt base = root.id() == ID_index ? to_index_expr(root).array()
                                         : to_member_expr(root).compound();
      root.swap(base);
    }

    if(root.id() != ID_symbol)
    {
      unknown_writes = true;
      return;
    }

    values.erase(root);
    clobbered.insert(root);
  }

  /// \return \p expr evaluated in the current state, or an empty optional if
  ///   it depends on a clobbered variable
  std::optional<exprt> evaluate(exprt expr) const
  {
    for(const exprt &c : clobbered)
    {
      const auto is_clobbered = [&c](const exprt &e) { return e == c; };
      if(has_subexpr(expr, is_clobbered))
        return {};
    }

    if(
      unknown_writes &&
      has_subexpr(
        expr,
        [](const exprt &e)
        { return e.id() == ID_index || e.id() == ID_dereference; }))
    {
      return {};
    }

    replace_expr(values, expr);
    return expr;
  }

private:
  replace_mapt values;
  std::set<exprt> clobbered;
  bool unknown_writes = false;
};

/// \return the coefficient of \p loop_counter in \p expr if \p expr is linear
///   in \p loop_counter with a constant coefficient. Type casts are ignored,
///   which is correct as long as no intermediate result overflows. This is
///   good enough for a candidate trip count, see \ref accelerated_trip_counts.
static std::optional<mp_integer>
counter_coefficient(const exprt &expr, const symbol_exprt &loop_counter)
{
  if(expr == loop_counter)
    return mp_integer{1};

  if(!has_subexpr(
       expr, [&loop_counter](const exprt &e) { return e == loop_counter; }))
  {
    return mp_integer{0};
  }

  if(expr.id() == ID_typecast)
    return counter_coefficient(to_typecast_expr(expr).op(), loop_counter);

  if(expr.id() == ID_unary_minus)
  {
    auto c = counter_coefficient(to_unary_minus_expr(expr).op(), loop_counter);
    if(!c.has_value())
      return {};
    return -*c;
  }

  if(expr.id() == ID_plus || expr.id() == ID_minus)
  {
    mp_integer sum{0};
    bool first = true;

    for(const exprt &op : expr.operands())
    {
      auto c = counter_coefficient(op, loop_counter);
      if(!c.has_value())
        return {};

      if(expr.id() == ID_minus && !first)
        sum -= *c;
      else
        sum += *c;

      first = false;
    }

    return sum;
  }

  if(expr.id() == ID_mult)
  {
    // Exactly one factor may depend on the loop counter, all others must be
    // constants.
    mp_integer product{1};
    std::optional<mp_integer> counter_factor;

    for(const exprt &op : expr.operands())
    {
      exprt simplified = op;
      while(simplified.id() == ID_typecast)
        simplified = to_typecast_expr(simplified).op();

      if(simplified.is_constant())
      {
        auto value = numeric_cast<mp_integer>(to_constant_expr(simplified));
        if(!value.has_value())
          return {};
        product *= *value;
      }
      else if(counter_factor.has_value())
        return {};
      else
      {
        counter_factor = counter_coefficient(op, loop_counter);
        if(!counter_factor.has_value())
          return {};
      }
    }

    if(!counter_factor.has_value())
      return mp_integer{0};

    return product * *counter_factor;
  }

  return {};
}

/// Finds the condition under which the loop exits at its exit test. The
/// assignments before the conditional jump are simulated in \p state.
/// \return the continuation condition, i.e., the negation of the exit
///   condition, not yet evaluated in \p state, or an empty optional if the
///   exit test is not a sequence of assignments followed by a conditional
///   jump out of the loop
static std::optional<exprt> continuation_condition(
  goto_programt::targett exit_test,
  const natural_loops_mutablet::natural_loopt &loop,
  forward_statet &state)
{
  // The loop header of a while or for loop is a conditional jump out of the
  // loop, possibly preceded by the overflow checks of the accelerator and by
  // instrumentation such as cost counters.
  const std::size_t max_steps = 64;
  goto_programt::targett t = exit_test;

  for(std::size_t step = 0; step < max_steps; ++step, ++t)
  {
    if(t->is_assign())
    {
      state.assign(t->assign_lhs(), t->assign_rhs());
      continue;
    }

    if(t->is_skip() || t->is_location() || t->is_assume() || t->is_assert())
      continue;

    if(!t->is_goto() || t->condition().is_true())
      return {};

    for(const auto &target : t->targets)
    {
      if(loop.contains(target))
        return {};
    }

    return not_exprt{t->condition()};
  }

  return {};
}

/// \return the conjuncts of \p condition, after removing double negations
static exprt::operandst conjuncts(exprt condition)
{
  while(condition.id() == ID_not && to_not_expr(condition).op().id() == ID_not)
  {
    exprt op = to_not_expr(to_not_expr(condition).op()).op();
    condition.swap(op);
  }

  if(condition.id() != ID_and)
    return {condition};

  exprt::operandst result;
  for(const exprt &op : condition.operands())
  {
    exprt::operandst inner = conjuncts(op);
    result.insert(result.end(), inner.begin(), inner.end());
  }
  return result;
}

/// Rewrites \p condition into one of `lhs < rhs`, `lhs <= rhs` and
/// `lhs != rhs`.
/// \return false if \p condition is not a comparison
static bool normalise_comparison(exprt &condition)
{
  bool negated = false;

  while(condition.id() == ID_not)
  {
    negated = !negated;
    exprt op = to_not_expr(condition).op();
    condition.swap(op);
  }

  if(
    condition.id() != ID_lt && condition.id() != ID_le &&
    condition.id() != ID_gt && condition.id() != ID_ge &&
    condition.id() != ID_equal && condition.id() != ID_notequal)
  {
    return false;
  }

  binary_relation_exprt &relation = to_binary_relation_expr(condition);
  irep_idt id = relation.id();

  if(negated)
  {
    if(id == ID_lt)
      id = ID_ge;
    else if(id == ID_le)
      id = ID_gt;
    else if(id == ID_gt)
      id = ID_le;
    else if(id == ID_ge)
      id = ID_lt;
    else if(id == ID_equal)
      id = ID_notequal;
    else
      id = ID_equal;
  }

  if(id == ID_equal)
    return false;

  if(id == ID_gt || id == ID_ge)
  {
    relation.lhs().swap(relation.rhs());
    id = id == ID_gt ? ID_lt : ID_le;
  }

  relation.id(id);
  return true;
}

/// \return the smallest number of iterations after which \p continuation,
///   a condition over the state after loop_counter iterations, is false, if
///   \p continuation compares two expressions that are linear in
///   \p loop_counter, see accelerated_trip_counts
static std::optional<exprt> comparison_trip_count(
  exprt continuation,
  const namespacet &ns,
  const symbol_exprt &loop_counter)
{
  if(!normalise_comparison(continuation))
    return {};

  const binary_relation_exprt &relation = to_binary_relation_expr(continuation);
  const typet &type = relation.lhs().type();

  if(
    (type.id() != ID_signedbv && type.id() != ID_unsignedbv) ||
    relation.rhs().type() != type)
  {
    return {};
  }

  auto lhs_step = counter_coefficient(relation.lhs(), loop_counter);
  auto rhs_step = counter_coefficient(relation.rhs(), loop_counter);
  if(!lhs_step.has_value() || !rhs_step.has_value())
    return {};

  // The continuation condition is lhs0 + step * k REL rhs0 after k iterations.
  const mp_integer step = *lhs_step - *rhs_step;

  exprt lhs0 = relation.lhs();
  exprt rhs0 = relation.rhs();
  const exprt zero = from_integer(0, loop_counter.type());
  replace_expr(loop_counter, zero, lhs0);
  replace_expr(loop_counter, zero, rhs0);
  lhs0 = simplify_expr(lhs0, ns);
  rhs0 = simplify_expr(rhs0, ns);

  // The first iteration is feasible, so lhs0 REL rhs0 holds and the
  // difference of the two sides fits into an unsigned type of the same width.
  // The difference is not simplified, as the simplifier would turn it into an
  // addition of a negated value, which the overflow checks of an enclosing
  // loop's accelerator would flag as an unsigned overflow.
  const unsignedbv_typet difference_type{to_bitvector_type(type).get_width()};
  const exprt lhs_u = typecast_exprt::conditional_cast(lhs0, difference_type);
  const exprt rhs_u = typecast_exprt::conditional_cast(rhs0, difference_type);
  const minus_exprt difference{rhs_u, lhs_u};

  exprt trip_count;

  if(relation.id() == ID_lt && step > 0)
  {
    // The smallest k with step * k >= difference.
    if(step == 1)
      trip_count = difference;
    else
    {
      trip_count = div_exprt{
        plus_exprt{difference, from_integer(step - 1, difference_type)},
        from_integer(step, difference_type)};
    }
  }
  else if(relation.id() == ID_le && step > 0)
  {
    // The smallest k with step * k > difference.
    exprt quotient = difference;
    if(step != 1)
      quotient = div_exprt{quotient, from_integer(step, difference_type)};
    trip_count = plus_exprt{quotient, from_integer(1, difference_type)};
  }
  else if(relation.id() == ID_notequal && step == 1)
    trip_count = difference;
  else if(relation.id() == ID_notequal && step == -1)
    trip_count = minus_exprt{lhs_u, rhs_u};
  else
    return {};

  return typecast_exprt::conditional_cast(trip_count, loop_counter.type());
}

std::vector<exprt> accelerated_trip_counts(
  const goto_programt &accelerator,
  goto_programt::targett exit_test,
  const natural_loops_mutablet::natural_loopt &loop,
  const namespacet &ns,
  symbol_exprt &loop_counter,
  bool &data_dependent)
{
  data_dependent = false;

  auto choice = accelerator.instructions.begin();
  while(choice != accelerator.instructions.end() &&
        !is_loop_counter_choice(*choice))
  {
    ++choice;
  }

  if(choice == accelerator.instructions.end())
    return {};

  loop_counter = to_symbol_expr(choice->assign_lhs());

  // The state after loop_counter iterations, over the state at the choice of
  // the loop counter.
  forward_statet state;
  for(auto it = std::next(choice); it != accelerator.instructions.end(); ++it)
  {
    if(it->is_assign())
      state.assign(it->assign_lhs(), it->assign_rhs());
    else if(!it->is_assume() && !it->is_skip() && !it->is_location())
      return {};
  }

  auto continuation = continuation_condition(exit_test, loop, state);
  if(!continuation.has_value())
    return {};

  // The loop exits as soon as one conjunct is false. Each conjunct that
  // compares linear expressions gives a candidate. Conjuncts that read
  // arrays, such as a[j] > x, are left to the accelerator's guard, which
  // requires them to hold in each of the iterations.
  std::vector<exprt> trip_counts;
  for(const exprt &conjunct : conjuncts(*continuation))
  {
    const auto evaluated = state.evaluate(conjunct);
    auto trip_count = evaluated.has_value()
                        ? comparison_trip_count(*evaluated, ns, loop_counter)
                        : std::optional<exprt>{};
    if(trip_count.has_value())
      trip_counts.push_back(std::move(*trip_count));
    else
      data_dependent = true;
  }

  return trip_counts;
}

/// Removes the assignments to variables that stash the value of a variable at
/// the beginning of the accelerator if the stashed value is never used. Such
/// a stash reads a variable whose value at the beginning of the inner loop
/// does not matter, e.g., the inner loop's overflow flag, which an enclosing
/// loop's accelerator would otherwise need to know from the previous iteration
/// of the enclosing loop.
static void remove_dead_stashes(goto_programt &summary)
{
  for(auto &instruction : summary.instructions)
  {
    if(
      !instruction.is_assign() || instruction.assign_lhs().id() != ID_symbol ||
      !has_prefix(
        id2string(to_symbol_expr(instruction.assign_lhs()).identifier()),
        "polynomial::stash"))
    {
      continue;
    }

    const irep_idt identifier =
      to_symbol_expr(instruction.assign_lhs()).identifier();
    bool is_read = false;

    for(const auto &other : summary.instructions)
    {
      if(&other == &instruction)
        continue;

      other.apply(
        [&identifier, &is_read](const exprt &expr)
        {
          if(has_symbol_expr(expr, identifier, false))
            is_read = true;
        });
    }

    if(!is_read)
      instruction.turn_into_skip();
  }
}

void build_summary(
  const goto_programt &accelerator,
  const exprt &trip_count,
  goto_programt &summary)
{
  summary.copy_from(accelerator);

  for(auto &instruction : summary.instructions)
  {
    if(is_loop_counter_choice(instruction))
    {
      instruction.assign_rhs_nonconst() = typecast_exprt::conditional_cast(
        trip_count, instruction.assign_lhs().type());
    }
  }

  remove_dead_stashes(summary);
}

std::size_t build_inner_loop_summaries(
  const goto_programt &accelerator,
  goto_programt::targett exit_test,
  const natural_loops_mutablet::natural_loopt &loop,
  const namespacet &ns,
  std::list<goto_programt> &summaries,
  bool &data_dependent)
{
  symbol_exprt loop_counter{irep_idt{}, typet{}};
  const std::vector<exprt> trip_counts = accelerated_trip_counts(
    accelerator, exit_test, loop, ns, loop_counter, data_dependent);

  for(const exprt &trip_count : trip_counts)
  {
    summaries.emplace_back();
    build_summary(accelerator, trip_count, summaries.back());
  }

  return trip_counts.size();
}
