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
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include "perf_detector.h"
#include "perf_jvm.h"
#include "perf_library.h"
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
      f9_reported.emplace(loop.header->location_number, call->location_number);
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
      f9_reported.emplace(loop.header->location_number, call->location_number);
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
    f9_reported.emplace(loop.header->location_number, call->location_number);
    findings.push_back(record);
  }
}

/// \return true if \p position, an index argument, is the last item:
///   `n - 1` for a member `n` (`a->len - 1`, `list.size() - 1`), where
///   either value may be a local with a single definition
static bool
last_position(const function_contextt &context, const exprt &position)
{
  const exprt p = assigned_value(context, position);
  if(p.id() != ID_minus || p.operands().size() != 2)
    return false;
  const exprt size = assigned_value(context, to_minus_expr(p).op0());
  return skip_typecast(to_minus_expr(p).op1()).is_one() &&
         size.id() == ID_member;
}

/// \return true if \p value, the value argument of a removal by value from
///   the linked list \p list, is the item of the list's head (`l->data`):
///   the removal finds it at once
static bool head_item(const exprt &value, const exprt &list)
{
  const exprt &v = skip_typecast(value);
  return v.id() == ID_member &&
         to_member_expr(v).struct_op().id() == ID_dereference &&
         skip_typecast(
           to_dereference_expr(to_member_expr(v).struct_op()).pointer()) ==
           skip_typecast(list);
}

/// \return the number of items of the array that \p collection, the
///   collection argument of a removal (`a->items`, `&a->items[0]`), is, if
///   it is an array of constant size: a removal moves at most that many
static std::optional<mp_integer> fixed_items(const exprt &collection)
{
  exprt e = skip_typecast(collection);
  if(
    e.id() == ID_address_of &&
    to_address_of_expr(e).object().id() == ID_index &&
    skip_typecast(to_index_expr(to_address_of_expr(e).object()).index())
      .is_zero())
  {
    e = to_index_expr(to_address_of_expr(e).object()).array();
  }
  if(e.type().id() != ID_array)
    return {};
  return numeric_cast<mp_integer>(to_array_type(e.type()).size());
}

bool perf_f9c_candidate(
  goto_programt::const_targett call,
  const std::set<irep_idt> &removing)
{
  // (the three kinds of call that detect_f9c reports)
  const irep_idt name = perf_callee_name(call->call_function());
  return perf_library_removal(name) != nullptr || perf_library_memmove(name) ||
         removing.count(name) != 0 ||
         (call->call_function().id() != ID_symbol && !removing.empty());
}

void perf_detectort::detect_f9c(const loop_contextt &loop)
{
  for(const auto &call : loop.calls)
  {
    const auto key =
      std::make_pair(loop.header->location_number, call->location_number);
    if(
      innermost.at(call) != loop.header || f9_reported.count(key) != 0 ||
      f7_reported.count(key) != 0 || !continues_iterating(loop, call))
    {
      continue;
    }
    const auto &arguments = call->call_arguments();
    const irep_idt name = perf_callee_name(call->call_function());
    // the C library tables
    if(const auto *row = perf_library_removal(name))
    {
      if(row->collection >= arguments.size())
        continue;
      const exprt &collection = skip_typecast(arguments[row->collection]);
      if(
        row->list && row->value.has_value() && *row->value < arguments.size() &&
        head_item(arguments[*row->value], collection))
      {
        continue;
      }
      perf_removalt removal;
      removal.kind = row->kind;
      removal.position = row->position;
      removal.operation = id2string(name);
      perf_patht path;
      path.root = perf_patht::roott::PARAMETER;
      path.parameter = row->collection;
      f9c_report(loop, call, name, collection, path, removal, true);
      continue;
    }
    // memmove(b, b + k, n): the rest of the buffer moved to its start
    if(
      perf_library_memmove(name) && arguments.size() >= 3 &&
      !skip_typecast(arguments[2]).is_constant() &&
      perf_advanced_pointer(arguments[0], arguments[1]))
    {
      perf_removalt removal;
      removal.kind = perf_removal_kindt::FRONT;
      removal.operation = id2string(name);
      perf_patht path;
      path.root = perf_patht::roott::PARAMETER;
      path.parameter = 0;
      f9c_report(
        loop, call, name, skip_typecast(arguments[0]), path, removal, true);
      continue;
    }
    // callees whose summaries remove or insert
    for(const auto &target : context.call_targets(call))
    {
      if(
        perf_library_effects(target).has_value() ||
        perf_jvm_operation(target, context.ns).has_value() ||
        perf_rust_operation(target, context.ns).has_value())
      {
        continue;
      }
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      for(const auto &entry : summary->removals)
      {
        const auto base = f7_base(entry.first, arguments, context.ns);
        if(!base.has_value())
          continue;
        // a callee that also resets or empties the collection (jdeparser's
        // writers insert into the current line and empty it at its end)
        // moves only what the call added
        if(
          summary->reset_fields.count(entry.first) != 0 ||
          summary->emptied_fields.count(entry.first) != 0)
        {
          perf_findingt record = make_record("F9", loop, call);
          record.pattern = "F9c";
          record.callee = target;
          record.reason = "`" + id2string(target) +
                          "` also resets the collection it removes from or "
                          "inserts into (" +
                          entry.second.operation + ")";
          dropped.push_back(record);
          continue;
        }
        f9c_report(loop, call, target, *base, entry.first, entry.second, false);
        if(f9_reported.count(key) != 0)
          break;
      }
      if(f9_reported.count(key) != 0)
        break;
    }
  }
}

void perf_detectort::f9c_report(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const irep_idt &callee,
  const exprt &base,
  const perf_patht &summary_path,
  const perf_removalt &removal,
  bool direct)
{
  const auto &arguments = call->call_arguments();
  perf_removal_kindt kind = removal.kind;
  // the position at this call: removals of the last item (and backward
  // walks that remove at their index) move nothing
  if(removal.position.has_value() && *removal.position < arguments.size())
  {
    const exprt &position = arguments[*removal.position];
    const exprt p = assigned_value(context, position);
    if(
      last_position(context, position) || decremented_in_loop(loop, position) ||
      (p.is_constant() && numeric_cast<mp_integer>(p).value_or(0) < 0))
    {
      return;
    }
    if(front_position(context, position))
    {
      kind = kind == perf_removal_kindt::INSERT
               ? perf_removal_kindt::INSERT_FRONT
               : perf_removal_kindt::FRONT;
    }
  }
  f7_sitet site;
  site.call = call;
  site.callee = callee;
  site.base = base;
  site.path = f7_callee_path(summary_path);
  site.summary_path = summary_path;
  // (the size member of a JVM collection is not shown)
  perf_patht shown = site.path;
  if(
    !shown.steps.empty() &&
    shown.steps.back().field.tag == "java::perf$collection")
  {
    shown.steps.pop_back();
  }
  const std::string text = argument_path_text(shown, context.to_string(base));
  perf_findingt record = make_record("F9", loop, call);
  record.pattern = "F9c";
  record.callee = callee;
  std::set<irep_idt> growing{callee, perf_callee_name(call->call_function())};
  if(summary_path.steps.empty())
  {
    // the collection is the object the argument points to: the pointer
    // must be the same in every iteration (calls that write the object's
    // contents do not make it another collection)
    if(const auto fresh = fresh_in_iteration(loop, base, call))
    {
      record.reason = "`" + text + "` is created anew in each iteration" +
                      perf_line_of(**fresh);
      dropped.push_back(record);
      return;
    }
    interferencet why;
    if(!value_invariant(loop, call, base, call, why))
    {
      record.reason = "the collection may differ between iterations" +
                      (why.reason.empty() ? std::string{} : ": " + why.reason);
      dropped.push_back(record);
      return;
    }
  }
  else if(const auto reason = f7_judge(loop, site, site, growing, text, record))
  {
    record.reason = *reason;
    dropped.push_back(record);
    return;
  }
  const bool insertion = kind == perf_removal_kindt::INSERT ||
                         kind == perf_removal_kindt::INSERT_FRONT;
  const std::string through =
    direct
      ? std::string{"`"} + removal.operation + "`"
      : "`" + id2string(callee) + "` (through `" + removal.operation + "`" +
          (removal.where.empty() ? "" : " in " + removal.where) + ")";
  switch(kind)
  {
  case perf_removal_kindt::BY_VALUE:
    record.size_expression =
      "each iteration searches `" + text +
      "` for a value and removes it: O(length) per iteration, O(n*m) for n "
      "removals from m items";
    record.fix =
      "remove the items in one pass (collect them in a hash set and filter "
      "once), or index the collection";
    break;
  case perf_removal_kindt::AT_INDEX:
    record.size_expression =
      "each iteration moves the items of `" + text +
      "` after the removed position: O(length) per iteration, O(n*m) for n "
      "removals from m items";
    record.fix =
      "remove the items in one pass (compact the items to keep), or remove "
      "from the end";
    break;
  case perf_removal_kindt::FRONT:
    record.size_expression =
      "each iteration moves all remaining items of `" + text +
      "` to its start: O(length) per iteration, O(n^2) for n items consumed";
    record.fix =
      "keep a read position (or use a double-ended queue) and move or "
      "release the consumed part once after the loop";
    break;
  case perf_removal_kindt::INSERT:
  case perf_removal_kindt::INSERT_FRONT:
    record.size_expression =
      "each iteration moves the items of `" + text +
      "` after the insertion position: O(length) per iteration, O(n^2) for "
      "n items inserted";
    record.fix =
      "insert all items in one operation (an insertion of a collection), or "
      "append and reorder once after the loop";
    break;
  }
  record.notes.push_back(
    through + (insertion ? " inserts into `" : " removes from `") + text +
    "` " + as_string(kind) + (direct ? "" : " (from its summary)"));
  // an array of constant size holds at most that many items (frr's
  // `memmove(gm_ifp->pending, gm_ifp->pending + 1, ...)` over an array of
  // GM_MAX_PENDING entries): the size gating makes a small cap small
  if(direct)
  {
    if(const auto items = fixed_items(base))
    {
      perf_finding_capt cap;
      cap.value = *items;
      cap.text =
        "`" + text + "` is an array of " + integer2string(*items) + " items";
      record.cap = cap;
    }
  }
  record.work.kind = perf_workt::kindt::QUADRATIC;
  f9_reported.emplace(loop.header->location_number, call->location_number);
  findings.push_back(record);
}
