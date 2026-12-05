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
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "perf_body_facts.h"
#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

#include <algorithm>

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

/// \return the calls in \p inner whose result \p expr is (through local
///   variables that \p inner assigns): `r = strcmp(q->name, key)` for `r`
static std::vector<goto_programt::const_targett> result_calls(
  const function_contextt &context,
  const natural_loopst::loopt &inner,
  const exprt &expr,
  std::size_t depth = 0)
{
  std::vector<goto_programt::const_targett> result;
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_symbol || depth >= 3)
    return result;
  const irep_idt &identifier = to_symbol_expr(e).identifier();
  if(context.is_global(identifier))
    return result;
  const auto definitions = context.definitions.find(identifier);
  if(definitions == context.definitions.end())
    return result;
  for(const auto &d : definitions->second)
  {
    if(!inner.contains(d))
      continue;
    if(d->is_function_call())
      result.push_back(d);
    else if(d->is_assign())
    {
      const auto more =
        result_calls(context, inner, d->assign_rhs(), depth + 1);
      result.insert(result.end(), more.begin(), more.end());
    }
  }
  return result;
}

bool perf_detectort::f6_value_changes(
  const loop_contextt &loop,
  const exprt &key,
  goto_programt::const_targett at) const
{
  interferencet why;
  if(!value_invariant(loop, at, key, at, why))
    return true;
  if(key.type().id() != ID_pointer)
    return false;
  // `&value`, `line + 1`: the key is what the pointer points to.
  const exprt &k = skip_typecast(key);
  if(k.id() == ID_address_of)
  {
    interferencet object;
    if(!value_invariant(loop, at, to_address_of_expr(k).object(), at, object))
      return true;
  }
  interferencet pointee;
  object_interference(loop, at, key, at, pointee);
  return pointee.found;
}

bool perf_detectort::f6_key_varies(
  const loop_contextt &loop,
  const std::set<irep_idt> &ivs,
  const exprt &key,
  goto_programt::const_targett at) const
{
  const exprt simplified = simplify_expr(skip_typecast(key), context.ns);
  if(simplified.is_constant() || simplified.id() == ID_string_constant)
    return false;
  for(const auto &iv : ivs)
  {
    if(has_symbol_expr(key, iv, false))
      return false;
  }
  if(f6_value_changes(loop, key, at))
    return true;
  // A key of an enclosing loop (libidn's pr29_4: the row of the outermost
  // loop's character, searched for after each combining mark): the same
  // search repeats in the iterations of the outer loop.
  for(const auto &other : natural_loops.loop_map)
  {
    if(
      other.first == loop.header || !other.second.contains(loop.header) ||
      loop.contains(other.first))
    {
      continue;
    }
    if(f6_value_changes(make_loop_context(other.first, other.second), key, at))
    {
      return true;
    }
  }
  return false;
}

std::optional<goto_programt::const_targett> perf_detectort::f6_key_comparison(
  const loop_contextt &loop,
  const natural_loopst::loopt &inner,
  const std::set<irep_idt> &ivs) const
{
  // In program order (the loop's instruction set is ordered by address).
  std::vector<goto_programt::const_targett> jumps;
  for(const auto &t : inner)
  {
    if(t->is_goto() && t->has_condition())
      jumps.push_back(t);
  }
  std::sort(
    jumps.begin(),
    jumps.end(),
    [](goto_programt::const_targett a, goto_programt::const_targett b)
    { return a->location_number < b->location_number; });
  for(const auto &t : jumps)
  {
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
      if(reads_a == reads_b)
        continue;
      const exprt &element = reads_a ? a : b;
      const exprt &key = reads_a ? b : a;
      if(f6_key_varies(loop, ivs, key, t))
        return t;
      // `strcmp(q->name, key) == 0`, `if(match(&a[j], &value))`: the key is
      // another argument of the call that compares.
      for(const auto &call : result_calls(context, inner, element))
      {
        for(const auto &argument : call->call_arguments())
        {
          if(
            !reads_element(context, inner, argument, ivs) &&
            f6_key_varies(loop, ivs, argument, t))
          {
            return t;
          }
        }
      }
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

/// \return true if \p expr mentions \p counter, or a local variable that
///   \p loop assigns outside \p inner from an expression that mentions it
///   (`length = j - i`)
static bool derived_from(
  const function_contextt &context,
  const loop_contextt &loop,
  const natural_loopst::loopt &inner,
  const exprt &expr,
  const irep_idt &counter)
{
  if(has_symbol_expr(expr, counter, false))
    return true;
  for(const auto &identifier : find_symbol_identifiers(expr))
  {
    if(context.is_global(identifier))
      continue;
    const auto definitions = context.definitions.find(identifier);
    if(definitions == context.definitions.end())
      continue;
    for(const auto &d : definitions->second)
    {
      if(
        loop.contains(d) && !inner.contains(d) && d->is_assign() &&
        has_symbol_expr(d->assign_rhs(), counter, false))
      {
        return true;
      }
    }
  }
  return false;
}

bool perf_detectort::f6_one_pass(
  const loop_contextt &loop,
  const natural_loopst::loopt &inner,
  const irep_idt &counter) const
{
  if(context.is_global(counter) || context.is_dirty(counter))
    return false;
  const auto definitions = context.definitions.find(counter);
  if(definitions == context.definitions.end())
    return false;
  // The starts of the inner loop: assignments of the counter in the outer
  // loop, outside the inner loop, that do not advance it.
  std::vector<goto_programt::const_targett> starts;
  for(const auto &d : definitions->second)
  {
    if(!loop.contains(d) || inner.contains(d))
      continue;
    if(!d->is_assign() || !has_symbol_expr(d->assign_rhs(), counter, false))
      starts.push_back(d);
  }
  // Never restarted (`src`, `i`, `p` advanced by both loops): the inner
  // loop continues where it stopped.
  if(starts.empty())
    return true;
  for(const auto &start : starts)
  {
    if(!start->is_assign())
      return false;
    // A start at the outer loop's cursor (`eol = buffer`, `j = i`) is one
    // pass if the outer loop then moves the cursor to where the inner loop
    // stopped (`buffer = eol + 1`, `i += length - 1` with `length = j - i`,
    // or a loop that advances it up to there).
    bool advanced = false;
    for(const auto &cursor : find_symbol_identifiers(start->assign_rhs()))
    {
      if(
        cursor == counter || context.is_global(cursor) ||
        context.is_dirty(cursor) || loop.assigned.count(cursor) == 0)
      {
        continue;
      }
      const auto cursor_definitions = context.definitions.find(cursor);
      if(cursor_definitions != context.definitions.end())
      {
        for(const auto &d : cursor_definitions->second)
        {
          advanced |=
            loop.contains(d) && !inner.contains(d) && d->is_assign() &&
            derived_from(context, loop, inner, d->assign_rhs(), counter);
        }
      }
      for(const auto &other : natural_loops.loop_map)
      {
        if(
          &other.second == &inner || !loop.contains(other.first) ||
          other.first == loop.header)
        {
          continue;
        }
        const auto other_bound = perf_counted_bound(context, other.second);
        if(
          other_bound.has_value() && other_bound->counter == cursor &&
          other_bound->bounds.size() == 1 &&
          derived_from(
            context, loop, inner, other_bound->bounds.front(), counter))
        {
          advanced = true;
        }
      }
    }
    if(!advanced)
      return false;
  }
  return true;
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
      // A constant bound, also one written as an expression (`5 - 1`,
      // `CHAR_BIT * sizeof(x)`, `ARRAY_SIZE(t)`, `1 << 15`): a table of
      // fixed size.
      if(simplify_expr(b, context.ns).is_constant())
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
      // A search starts from the collection in every iteration; an inner
      // loop that shares the outer loop's cursor makes one pass with it.
      if(f6_one_pass(loop, inner.second, bound->counter))
        continue;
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

    // A search compares the items with a key that varies with the outer
    // loop: not with a constant (`q->type == T`, `a[j] == NULL`), with a
    // value that is the same in every iteration, or with arithmetic on the
    // inner counter (`(i + j) % 2 == 0`), which filter or traverse.
    const auto comparison = f6_key_comparison(loop, inner.second, ivs);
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
    // Selections (no exit at a match) were large savings in none of 20
    // triaged findings (breadth triage B): a per-item join over two
    // collections, large only if both grow with the input.
    if(!exits)
    {
      record.not_large =
        "the inner loop does not stop at a match (a selection, not a "
        "search): large only if both collections grow with the input";
    }
    record.fix =
      "index the items once (e.g. a hash table or a table by "
      "key) instead of searching them in every iteration";
    findings.push_back(record);
  }
}
