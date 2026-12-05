/*******************************************************************\

Module: Performance findings: F9, shifting at the front in a loop

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F9, a loop that removes or inserts items at the
/// front of an array-backed collection (Rust's `Vec::remove(0)`,
/// `Vec::drain(..k)`, `Vec::insert(0, x)`, `String::remove(0)`). Each call
/// moves all items after the front, so n iterations over n items cost
/// O(n^2); a double-ended queue (`VecDeque::pop_front`/`push_front`), an
/// index, or one `drain` after the loop costs O(n). F7 covers insertions
/// (they walk and grow the collection) unless it reported the call already;
/// removals shrink the collection and are only found here. For JVM lists,
/// a removal by value (`List.remove(Object)`) per iteration is reported too:
/// each call searches the list and moves the items after the match.

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/std_expr.h>

#include "perf_detector.h"
#include "perf_jvm.h"
#include "perf_rust.h"
#include "perf_util.h"

/// \return true if \p position, an index or range argument of a removal or
///   insertion, selects the front: the constant 0, a local with a single
///   definition that is 0, or a range from 0 (`..k`, `0..k`)
static bool
front_position(const function_contextt &context, const exprt &position)
{
  exprt p = skip_typecast(position);
  for(std::size_t depth = 0; depth < 3 && p.id() == ID_symbol; ++depth)
  {
    if(p.type().id() == ID_struct_tag)
    {
      const struct_typet &s =
        context.ns.follow_tag(to_struct_tag_type(p.type()));
      // `..k` (RangeTo, RangeToInclusive): no start
      if(!s.has_component("start"))
        return s.has_component("end");
    }
    const auto definition =
      context.single_definition(to_symbol_expr(p).identifier());
    if(!definition.has_value())
      return false;
    p = skip_typecast((*definition)->assign_rhs());
  }
  if(p.is_constant())
    return p.is_zero();
  if(p.id() == ID_struct && p.type().id() == ID_struct_tag)
  {
    const struct_typet &s = context.ns.follow_tag(to_struct_tag_type(p.type()));
    if(!s.has_component("start"))
      return s.has_component("end");
    const std::size_t index = s.component_number("start");
    return index < p.operands().size() &&
           skip_typecast(p.operands()[index]).is_zero();
  }
  return false;
}

/// \return \p e without type casts and, for a local with a single
///   assignment (up to three in a chain), its assigned value
static exprt assigned_value(const function_contextt &context, const exprt &e)
{
  exprt p = skip_typecast(e);
  for(std::size_t depth = 0; depth < 3 && p.id() == ID_symbol; ++depth)
  {
    const auto definition =
      context.single_definition(to_symbol_expr(p).identifier());
    if(!definition.has_value() || !(*definition)->is_assign())
      break;
    p = skip_typecast((*definition)->assign_rhs());
  }
  return p;
}

/// \return true if \p position, an index argument, is the last item of a
///   JVM collection: `size - 1`, where either value may be a local with a
///   single definition (`list.remove(list.size() - 1)`)
static bool
end_position(const function_contextt &context, const exprt &position)
{
  const exprt p = assigned_value(context, position);
  if(p.id() != ID_minus || p.operands().size() != 2)
    return false;
  const exprt size = assigned_value(context, to_minus_expr(p).op0());
  return skip_typecast(to_minus_expr(p).op1()).is_one() &&
         size.id() == ID_member &&
         to_member_expr(size).get_component_name() == "size";
}

/// \return true if \p position is a variable that \p loop decrements: a
///   loop that walks a collection backwards and removes at its index removes
///   the last item in the common case (`for(i = size - 1; ...; --i)
///   remove(i)` after the items behind it were removed)
static bool
decremented_in_loop(const loop_contextt &loop, const exprt &position)
{
  const exprt &p = skip_typecast(position);
  if(p.id() != ID_symbol)
    return false;
  for(const auto &t : *loop.loop)
  {
    if(!t->is_assign() || t->assign_lhs() != p)
      continue;
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(
      rhs.id() == ID_minus && skip_typecast(to_minus_expr(rhs).op0()) == p &&
      skip_typecast(to_minus_expr(rhs).op1()).is_constant())
    {
      return true;
    }
    if(
      rhs.id() == ID_plus && skip_typecast(to_plus_expr(rhs).op0()) == p &&
      skip_typecast(to_plus_expr(rhs).op1()).is_constant())
    {
      const auto step =
        numeric_cast<mp_integer>(skip_typecast(to_plus_expr(rhs).op1()));
      if(step.has_value() && *step < 0)
        return true;
    }
  }
  return false;
}

void perf_detectort::detect_f9(const loop_contextt &loop)
{
  for(const auto &call : loop.calls)
  {
    if(
      innermost.at(call) != loop.header ||
      call->call_function().id() != ID_symbol || call->call_arguments().empty())
    {
      continue;
    }
    const irep_idt &callee = to_symbol_expr(call->call_function()).identifier();
    auto operation = perf_rust_operation(callee, context.ns);
    const bool jvm = !operation.has_value();
    if(jvm)
      operation = perf_jvm_operation(callee, context.ns);
    // JVM collections: a removal by value (List.remove(Object)) searches
    // the list and moves the items after the match, wherever it is
    const bool by_value = jvm && operation.has_value() &&
                          operation->kind == perf_rust_opt::REMOVE &&
                          !operation->position.has_value() && !operation->deque;
    if(
      !operation.has_value() || operation->deque ||
      (!operation->position.has_value() && !by_value) ||
      (operation->kind != perf_rust_opt::REMOVE &&
       operation->kind != perf_rust_opt::INSERT))
    {
      continue;
    }
    const auto &arguments = call->call_arguments();
    if(!by_value && *operation->position >= arguments.size())
      continue;
    // JVM collections and builders: a removal at any index but the last
    // moves the items after it (list.remove(i) in a filtering loop,
    // StringBuilder.deleteCharAt(i) and replace)
    const bool at_index =
      !by_value && jvm && operation->kind == perf_rust_opt::REMOVE &&
      !front_position(context, arguments[*operation->position]) &&
      !end_position(context, arguments[*operation->position]) &&
      !decremented_in_loop(loop, arguments[*operation->position]);
    if(
      !by_value && !at_index &&
      !front_position(context, arguments[*operation->position]))
    {
      continue;
    }
    if(!continues_iterating(loop, call))
      continue;
    if(
      f7_reported.count(
        {loop.header->location_number, call->location_number}) != 0)
    {
      continue;
    }
    perf_findingt record = make_record("F9", loop, call);
    record.callee = callee;
    record.operation = call_text(call);
    interferencet why;
    if(!value_invariant(loop, call, arguments.front(), call, why))
    {
      record.reason = "the collection may differ between iterations" +
                      (why.reason.empty() ? std::string{} : ": " + why.reason);
      dropped.push_back(record);
      continue;
    }
    if(const auto fresh = fresh_in_iteration(loop, arguments.front(), call))
    {
      record.reason = "the collection is created anew in each iteration" +
                      perf_line_of(**fresh);
      dropped.push_back(record);
      continue;
    }
    const bool removal = operation->kind == perf_rust_opt::REMOVE;
    if(at_index)
    {
      record.size_expression =
        "each iteration moves the items after the removed index: "
        "O(length) per iteration, O(n*m) for n removals from m items";
      record.fix =
        "remove the items in one pass (removeIf, or copy the items to keep "
        "into a new list or builder)";
      record.notes.push_back(
        "`" + id2string(context.ns.lookup(callee).pretty_name) +
        "` at an index other than the last shifts the items after it");
      record.work.kind = perf_workt::kindt::QUADRATIC;
      findings.push_back(record);
      continue;
    }
    if(by_value)
    {
      record.size_expression =
        "each iteration searches the collection for a value and moves the "
        "items after it: O(length) per iteration, O(n*m) for n removals "
        "from m items";
      record.fix =
        "collect the values to remove in a hash set and remove them in one "
        "pass (removeIf with the set, or filter into a new list)";
      record.notes.push_back(
        "`" + id2string(context.ns.lookup(callee).pretty_name) +
        "` searches the list by value and shifts the remaining items down");
      record.work.kind = perf_workt::kindt::QUADRATIC;
      findings.push_back(record);
      continue;
    }
    record.size_expression =
      std::string{
        "each iteration moves all items after the front of the "
        "collection: O(length) per iteration, O(n^2) for n "} +
      (removal ? "items removed" : "items inserted");
    if(jvm)
    {
      record.fix =
        removal ? "use a double-ended queue (ArrayDeque.pollFirst), or walk "
                  "the items with an index and clear the list once after the "
                  "loop"
                : "use a double-ended queue (ArrayDeque.addFirst), or add at "
                  "the end and reverse once after the loop";
    }
    else
    {
      record.fix =
        removal ? "use a double-ended queue (VecDeque::pop_front), or walk the "
                  "items with an index or an iterator and drain them once "
                  "after the loop"
                : "use a double-ended queue (VecDeque::push_front), or push at "
                  "the back and reverse once after the loop";
    }
    record.notes.push_back(
      "`" + id2string(context.ns.lookup(callee).pretty_name) +
      "` at the front " +
      (removal ? "shifts the remaining items down" : "shifts all items up"));
    record.work.kind = perf_workt::kindt::QUADRATIC;
    findings.push_back(record);
  }
}
