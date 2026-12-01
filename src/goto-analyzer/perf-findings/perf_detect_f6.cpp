/*******************************************************************\

Module: Performance findings: F6 linear searches in loops

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F6, a linear search per iteration: each iteration
/// of a loop searches a collection by comparing its elements with a key (an
/// inner loop over the collection, or a call that walks it), so n
/// iterations over a collection of m items cost O(n*m). The cheaper
/// equivalent builds an index (a hash table, or a table by key) once, at
/// O(n+m). Collections that the iterations grow are F7
/// (perf_detect_f7.cpp); this detector covers collections that the loop
/// does not grow, and triangular searches of the items before the current
/// one (duplicate checks).

#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "perf_body_facts.h"
#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

/// \return true if \p expr reads (through local variables that \p inner
///   assigns, and the arguments of calls that assign them) one of the
///   variables \p ivs, other than as the whole expression: `a[j]`, `q->id`,
///   `strcmp(q->name, key)`, but not `q` or `(T)q`
static bool reads_element(
  const function_contextt &context,
  const natural_loopst::loopt &inner,
  const exprt &expr,
  const std::set<irep_idt> &ivs,
  std::size_t depth = 0)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_symbol && ivs.count(to_symbol_expr(e).identifier()) != 0)
    return false;
  for(const auto &identifier : find_symbol_identifiers(e))
  {
    if(ivs.count(identifier) != 0)
      return true;
    if(depth >= 3 || context.is_global(identifier))
      continue;
    const auto definitions = context.definitions.find(identifier);
    if(definitions == context.definitions.end())
      continue;
    for(const auto &d : definitions->second)
    {
      if(!inner.contains(d))
        continue;
      if(d->is_assign())
      {
        // `x = q->id` reads an element; `x = q` is the variable itself.
        if(reads_element(context, inner, d->assign_rhs(), ivs, depth + 1))
          return true;
      }
      else if(d->is_function_call())
      {
        for(const auto &argument : d->call_arguments())
        {
          const exprt &a = skip_typecast(argument);
          bool mentions = false;
          for(const auto &iv : ivs)
            mentions |= has_symbol_expr(a, iv, false);
          if(
            mentions || reads_element(context, inner, argument, ivs, depth + 1))
          {
            return true;
          }
        }
      }
    }
  }
  return false;
}

/// \return the first conditional jump of \p inner (other than its own
///   bound tests) whose condition compares, with `==` or `!=`, an element
///   that \p inner reads through \p ivs with something else: the
///   comparison of a search or a selection by key
static std::optional<goto_programt::const_targett> element_comparison(
  const function_contextt &context,
  const natural_loopst::loopt &inner,
  const std::set<irep_idt> &ivs)
{
  for(const auto &t : inner)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    std::vector<const exprt *> work{&t->condition()};
    while(!work.empty())
    {
      const exprt &c = skip_typecast(*work.back());
      work.pop_back();
      if(
        c.id() == ID_not || c.id() == ID_and || c.id() == ID_or ||
        c.id() == ID_if)
      {
        for(const auto &op : c.operands())
          work.push_back(&op);
        continue;
      }
      if(c.id() != ID_equal && c.id() != ID_notequal)
        continue;
      const exprt &a = to_binary_expr(c).lhs();
      const exprt &b = to_binary_expr(c).rhs();
      const bool reads_a = reads_element(context, inner, a, ivs);
      const bool reads_b = reads_element(context, inner, b, ivs);
      if(reads_a != reads_b)
        return t;
    }
  }
  return {};
}

/// \return true if every assignment of the local variable \p bound in
///   \p loop decreases it by a constant (`n--`, `n -= 2`)
static bool only_decreased(
  const function_contextt &context,
  const loop_contextt &loop,
  const exprt &bound)
{
  const irep_idt &identifier = to_symbol_expr(bound).identifier();
  if(context.is_global(identifier) || context.is_dirty(identifier))
    return false;
  const auto definitions = context.definitions.find(identifier);
  if(definitions == context.definitions.end())
    return false;
  bool any = false;
  for(const auto &d : definitions->second)
  {
    if(!loop.contains(d))
      continue;
    if(!d->is_assign())
      return false;
    const exprt &rhs = skip_typecast(d->assign_rhs());
    if(
      rhs.id() != ID_minus || rhs.operands().size() != 2 ||
      skip_typecast(to_minus_expr(rhs).op0()) != bound ||
      !skip_typecast(to_minus_expr(rhs).op1()).is_constant())
    {
      return false;
    }
    any = true;
  }
  return any;
}

bool perf_detectort::f6_search_call(
  const irep_idt &callee,
  const f2_candidatet &candidate) const
{
  if(
    perf_library_effects(callee).has_value() ||
    context.body_summary(callee) == nullptr)
  {
    return false;
  }
  const perf_traversed_argumentt &traversed = *candidate.traversed;
  return traversed.list || !traversed.path.empty() ||
         !traversed.link.tag.empty();
}

void perf_detectort::detect_f6(const loop_contextt &loop)
{
  const std::set<unsigned> once = perf_once_region(context, true, loop.loop);
  const auto outer_bound = perf_counted_bound(context, *loop.loop);
  for(const auto &inner : natural_loops.loop_map)
  {
    if(inner.first == loop.header || !loop.contains(inner.first))
      continue;
    // Reported at the innermost loop that contains the inner loop.
    bool nested_deeper = false;
    for(const auto &middle : natural_loops.loop_map)
    {
      nested_deeper |=
        middle.first != loop.header && middle.first != inner.first &&
        loop.contains(middle.first) && middle.second.contains(inner.first) &&
        !inner.second.contains(middle.first);
    }
    if(nested_deeper)
      continue;
    if(
      !continues_iterating(loop, inner.first) ||
      once.count(inner.first->location_number) != 0 ||
      f7_nested.count(
        {loop.header->location_number, inner.first->location_number}) != 0)
    {
      continue;
    }

    // The collection: a counted loop with a bound that the outer loop does
    // not change (or the outer loop's counter: the items before the current
    // one), or a list walk from a head that it does not change.
    std::set<irep_idt> ivs;
    std::string collection;
    bool triangular = false;
    if(const auto bound = perf_counted_bound(context, inner.second))
    {
      if(bound->bounds.size() != 1)
        continue;
      const exprt &b = skip_typecast(bound->bounds.front());
      if(b.is_constant())
        continue;
      interferencet why;
      why.ignore_unknown_calls = true;
      if(
        outer_bound.has_value() && b.id() == ID_symbol &&
        to_symbol_expr(b).identifier() == outer_bound->counter)
      {
        triangular = true;
      }
      else if(!value_invariant(loop, inner.first, b, inner.first, why))
      {
        // A bound that the outer loop only decreases (`oldNum--` after a
        // match is removed) is at most its value on entry.
        if(b.id() != ID_symbol || !only_decreased(context, loop, b))
          continue;
      }
      ivs.insert(bound->counter);
      collection = "`" + context.to_string(b) + "` items";
    }
    else
    {
      // `for(q = head; q; q = q->next)`: a local cursor that the inner loop
      // advances through a member of what it points to, and that the outer
      // loop sets (outside the inner loop) only to the same head.
      for(const auto &t : inner.second)
      {
        if(!t->is_assign() || t->assign_lhs().id() != ID_symbol)
          continue;
        const irep_idt &q = to_symbol_expr(t->assign_lhs()).identifier();
        const exprt &rhs = skip_typecast(t->assign_rhs());
        const bool advances =
          rhs.id() == ID_member &&
          skip_typecast(to_member_expr(rhs).struct_op()).id() ==
            ID_dereference &&
          skip_typecast(
            to_dereference_expr(skip_typecast(to_member_expr(rhs).struct_op()))
              .pointer()) == t->assign_lhs();
        if(!advances || context.is_global(q) || context.is_dirty(q))
          continue;
        const auto definitions = context.definitions.find(q);
        if(definitions == context.definitions.end())
          continue;
        std::optional<exprt> head;
        bool valid = true;
        for(const auto &d : definitions->second)
        {
          if(inner.second.contains(d))
            continue;
          if(!loop.contains(d))
            continue;
          interferencet why;
          why.ignore_unknown_calls = true;
          if(
            !d->is_assign() || skip_typecast(d->assign_rhs()).is_constant() ||
            !value_invariant(loop, d, d->assign_rhs(), d, why))
          {
            valid = false;
            break;
          }
          head = d->assign_rhs();
        }
        if(!valid || !head.has_value())
          continue;
        ivs.insert(q);
        collection = "the list from `" + context.to_string(*head) + "`";
        break;
      }
      if(ivs.empty())
        continue;
    }

    const auto comparison = element_comparison(context, inner.second, ivs);
    if(!comparison.has_value())
      continue;
    // A triangular loop is a search for an earlier item only if it stops at
    // a match.
    bool exits = false;
    for(const auto &target : (*comparison)->targets)
      exits |= !inner.second.contains(target);
    exits |= !inner.second.contains(std::next(*comparison));
    if(triangular && !exits)
      continue;

    perf_findingt record = make_record("F6", loop, inner.first);
    // `for(;;)` headers may have no line: the first instruction with one.
    for(auto t = inner.first;
        record.site_location.get_line().empty() &&
        t != context.goto_function.body.instructions.end() &&
        inner.second.contains(t);
        ++t)
    {
      record.site_location = t->source_location();
    }
    record.work.kind = perf_workt::kindt::SEARCH;
    record.operation = "inner loop over " + collection;
    record.notes.push_back(
      "the inner loop" + perf_line_of(*inner.first) + " " +
      (exits ? "searches " : "selects from ") + collection +
      " by comparing them with a key" + perf_line_of(**comparison));
    if(triangular)
    {
      record.notes.push_back(
        "the inner loop runs up to the outer loop's index: it searches the "
        "items before the current one (a duplicate check)");
    }
    record.size_expression =
      "each iteration " + std::string{exits ? "searches" : "scans"} + " " +
      collection + ": O(n*m) for n iterations and m " + "items";
    record.fix =
      "index the items once (e.g. a hash table or a table by "
      "key) instead of searching them in every iteration";
    findings.push_back(record);
  }
}
