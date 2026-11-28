/*******************************************************************\

Module: Performance findings: F4 quadratic accumulation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F4, quadratic accumulation: each iteration appends
/// to a buffer at a cost linear in the current size of the buffer

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "perf_body_facts.h"
#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

#include <functional>

void perf_detectort::detect_f4_realloc(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_accumulatort &accumulator)
{
  const auto &arguments = call->call_arguments();
  perf_findingt record = make_record("F4", loop, call);
  auto drop = [this, &record](const std::string &reason)
  {
    record.reason = reason;
    dropped.push_back(record);
  };
  if(accumulator.target >= arguments.size())
    return;
  for(const auto index : accumulator.size_arguments)
  {
    if(index >= arguments.size())
      return;
  }
  const exprt &pointer = arguments[accumulator.target];
  if(!assigned_only_from(loop, pointer, call))
  {
    drop("the reallocated block is not carried to the next iteration");
    return;
  }
  interferencet why;
  if(!lvalue_invariant(loop, call, pointer, why))
  {
    drop(
      "the reallocated pointer is stored in a different place in each "
      "iteration: " +
      why.reason);
    return;
  }

  // Expand variables that the loop assigns from other expressions (e.g. a
  // `new_size = len + n + 1` before the call).
  std::map<irep_idt, std::vector<exprt>> definitions;
  for(const auto &t : *loop.loop)
  {
    if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
    {
      definitions[to_symbol_expr(t->assign_lhs()).identifier()].push_back(
        t->assign_rhs());
    }
    else if(t->is_function_call() && t->call_lhs().id() == ID_symbol)
    {
      definitions[to_symbol_expr(t->call_lhs()).identifier()].push_back(
        side_effect_expr_function_callt{
          t->call_function(), t->call_arguments(), t->call_lhs().type(), {}});
    }
  }

  // Classify the variables of the size expression by how the loop assigns
  // them:
  // - arithmetic: only `v = v + e` with e not mentioning v;
  // - geometric: `v = v * k`, `v = v + v / 2`, or a capacity computed as a
  //   multiple of another variable;
  // - content: `v = strlen(p)` for the reallocated pointer p;
  // - other assignments (per-iteration amounts, resets) are neutral, and
  //   variables computed from others are looked through.
  const exprt &pointer_value = skip_typecast(pointer);
  std::vector<std::string> growing;
  bool geometric = false;
  std::set<irep_idt> visited;

  std::function<void(const exprt &, std::size_t)> classify =
    [&](const exprt &expr, std::size_t depth)
  {
    for(const auto &id : find_symbol_identifiers(expr))
    {
      const auto definition = definitions.find(id);
      if(definition == definitions.end() || !visited.insert(id).second)
        continue;
      bool self_increment = true;
      bool content = false;
      bool other = false;
      std::string increment;
      for(const auto &rhs_full : definition->second)
      {
        const exprt &rhs = skip_typecast(rhs_full);
        if(rhs.id() == ID_side_effect)
        {
          const auto &call_expr = to_side_effect_expr_function_call(rhs);
          const perf_traversalt *traversal =
            perf_library_traversal(perf_callee_name(call_expr.function()));
          self_increment = false;
          if(
            traversal != nullptr && !traversal->comparison &&
            !traversal->list && !call_expr.arguments().empty() &&
            skip_typecast(call_expr.arguments().front()) == pointer_value)
          {
            content = true;
          }
          else
            other = true;
          continue;
        }
        if(!has_symbol_expr(rhs, id, false))
        {
          self_increment = false;
          other = true;
          if(perf_scales_variable(rhs))
            geometric = true;
          else if(depth < 3)
            classify(rhs, depth + 1);
          continue;
        }
        if(rhs.id() == ID_plus && rhs.operands().size() == 2)
        {
          const exprt &a = skip_typecast(to_plus_expr(rhs).op0());
          const exprt &b = skip_typecast(to_plus_expr(rhs).op1());
          const exprt *amount = nullptr;
          if(a.id() == ID_symbol && to_symbol_expr(a).identifier() == id)
            amount = &b;
          else if(b.id() == ID_symbol && to_symbol_expr(b).identifier() == id)
            amount = &a;
          if(amount != nullptr && !has_symbol_expr(*amount, id, false))
          {
            increment = context.to_string(*amount);
            continue;
          }
        }
        self_increment = false;
        if(rhs.id() == ID_minus)
          other = true;
        else
          geometric = true;
      }
      const std::string name = id2string(context.ns.lookup(id).base_name);
      if(self_increment && !increment.empty())
        growing.push_back("`" + name + "` grows by " + increment);
      else if(content && !other)
        growing.push_back("`" + name + "` is the length of the block");
    }
  };

  exprt size = arguments[accumulator.size_arguments.front()];
  for(std::size_t i = 1; i < accumulator.size_arguments.size(); ++i)
    size = mult_exprt{size, arguments[accumulator.size_arguments[i]]};
  classify(size, 0);

  if(geometric)
  {
    drop("the size grows geometrically");
    return;
  }
  if(growing.empty())
  {
    drop("the size does not grow by a recognised amount in the loop");
    return;
  }
  std::string what;
  for(const auto &g : growing)
    what += (what.empty() ? "" : ", ") + g;
  record.size_expression = "new size `" + context.to_string(size) +
                           "`: " + what +
                           "; each reallocation may copy the whole block, "
                           "O(n^2) bytes copied for n bytes appended";
  record.fix =
    "grow the capacity geometrically (e.g. double it) and keep the "
    "used size separately";
  findings.push_back(record);
}

/// \return the path \p path of a callee in terms of the call's argument
///   \p argument, as text
static std::string
caller_path_text(const perf_patht &path, std::string argument)
{
  if(path.steps.empty())
    return argument;
  if(argument.find_first_of(" +-*&()[]") != std::string::npos)
    argument = "(" + argument + ")";
  perf_patht p = path;
  if(
    !p.steps.empty() && p.steps.back().dereference &&
    p.steps.back().field.tag.empty())
  {
    p.steps.pop_back();
  }
  return p.to_string(argument);
}

bool perf_detectort::accumulation_target_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const function_summaryt &summary,
  const perf_accumulation_factt &fact,
  interferencet &why) const
{
  const auto &arguments = call->call_arguments();
  const exprt &target = arguments[fact.object.parameter];
  const irep_idt callee = perf_callee_name(call->call_function());
  if(fact.object.steps.empty())
  {
    // The object the argument points to: `list = append(list, x)` (the
    // function returns the start of the list) or `append(list, x)` on the
    // same list in each iteration.
    if(
      summary.returns_argument == fact.object.parameter &&
      assigned_only_from(loop, target, call))
    {
      return lvalue_invariant(loop, call, target, why);
    }
    return value_invariant(loop, call, target, call, why);
  }
  // A member of (an object reached from) the argument's object: the
  // argument must be the same, and the members on the way must not change.
  if(!value_invariant(loop, call, target, call, why))
    return false;
  std::set<perf_fieldt> fields = fact.object.loaded_fields();
  if(fact.counter.has_value())
  {
    const auto counter = fact.counter->loaded_fields();
    fields.insert(counter.begin(), counter.end());
    if(const auto field = fact.counter->last_field())
      fields.insert(*field);
  }
  field_interference(loop, fields, &target, call, {callee}, why);
  return !why.found;
}

bool perf_detectort::detect_f4_accumulation(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const function_summaryt &summary,
  const perf_accumulation_factt &fact)
{
  const irep_idt callee = perf_callee_name(call->call_function());
  const exprt &target = call->call_arguments()[fact.object.parameter];
  perf_findingt record = make_record("F4", loop, call);
  if(fact.kind == perf_accumulationt::REALLOC && fact.increment.empty())
  {
    record.reason = "`" + id2string(callee) +
                    "` reallocates a block, but does not increase its size";
    dropped.push_back(record);
    return false;
  }
  interferencet strict;
  if(!accumulation_target_invariant(loop, call, summary, fact, strict))
  {
    interferencet assumed;
    assumed.ignore_unknown_calls = true;
    if(!accumulation_target_invariant(loop, call, summary, fact, assumed))
    {
      record.reason = "the accumulated object may differ between iterations: " +
                      strict.reason;
      dropped.push_back(record);
      return false;
    }
    record.evidence = perf_evidencet::ASSUMED;
    for(const auto &name : assumed.assumed_callees)
    {
      record.notes.push_back(
        "assumes that `" + name +
        "` does not change where the loop accumulates");
    }
  }
  if(summary.effects.unknown)
  {
    record.evidence = perf_evidencet::ASSUMED;
    record.notes.push_back(
      "assumes that `" + id2string(callee) +
      "` does not reset what it accumulates (it calls functions with unknown "
      "effects)");
  }
  const std::string via = fact.via.empty() || fact.via == callee
                            ? std::string{}
                            : ", in `" + id2string(fact.via) + "`";
  const std::string object =
    caller_path_text(fact.object, context.to_string(target));
  record.notes.push_back(
    "`" + id2string(callee) + "` accumulates into `" + object +
    "` (from its summary" + via + ")");
  switch(fact.kind)
  {
  case perf_accumulationt::STRING_APPEND:
  case perf_accumulationt::STRING_CONCAT_NEW:
    record.size_expression = "each call appends to the string `" + object +
                             "`, scanning and copying it: O(n^2) characters "
                             "for n appended";
    record.fix =
      "collect the pieces in a buffer with a length and geometric growth, "
      "and store the result once";
    break;
  case perf_accumulationt::LIST_APPEND:
    record.size_expression =
      "each call walks the list `" + object + "` to its end (via `" +
      id2string(fact.link.member) + "`) to append: O(n^2) steps for n elements";
    record.fix = "keep a pointer to the last element and link after it";
    break;
  case perf_accumulationt::REALLOC:
    record.size_expression =
      "each call reallocates the block `" + object + "` to grow `" +
      caller_path_text(*fact.counter, context.to_string(target)) + "` by " +
      fact.increment +
      ": each reallocation may copy the whole block, O(n^2) for n elements";
    record.fix =
      "grow the capacity geometrically (e.g. double it) and keep the used "
      "size separately";
    break;
  }
  findings.push_back(record);
  return true;
}

bool perf_detectort::detect_f4_callee(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  // A function with a body that accumulates into an object reachable from
  // its argument, called on the same object in every iteration: e.g.
  // `list = append(list, x)` where append walks to the end, or
  // `add_content(node, s)` where add_content does
  // `node->content = xmlStrncat(node->content, s)`.
  const irep_idt callee = perf_callee_name(call->call_function());
  const function_summaryt *summary = context.body_summary(callee);
  if(summary == nullptr || perf_library_effects(callee).has_value())
    return false;
  for(const auto &fact : summary->accumulations)
  {
    if(fact.object.parameter >= call->call_arguments().size())
      continue;
    if(
      fact.kind == perf_accumulationt::STRING_APPEND &&
      fact.object.steps.empty() &&
      small_object(call, call->call_arguments()[fact.object.parameter], {})
        .value_or(false))
    {
      continue;
    }
    if(detect_f4_accumulation(loop, call, *summary, fact))
      return true;
  }
  return false;
}

std::optional<std::string> perf_detectort::grown_in_loop(
  const loop_contextt &loop,
  const exprt &argument,
  const perf_patht &counter,
  std::set<irep_idt> &growing) const
{
  std::optional<std::string> result;
  // Paths in the loop that run once per execution of the loop.
  const std::set<unsigned> once = perf_once_region(context, true, loop.loop);
  for(const auto &t : loop.calls)
  {
    const function_summaryt *summary =
      context.body_summary(perf_callee_name(t->call_function()));
    if(summary == nullptr)
      continue;
    const auto grown = summary->grown_fields.find(counter);
    // The growth must repeat: the call is on a path back to the header that
    // is not guarded by a flag set on it (once per call of the function).
    if(
      grown != summary->grown_fields.end() &&
      counter.parameter < t->call_arguments().size() &&
      skip_typecast(t->call_arguments()[counter.parameter]) ==
        skip_typecast(argument) &&
      continues_iterating(loop, t) && once.count(t->location_number) == 0)
    {
      growing.insert(perf_callee_name(t->call_function()));
      result = grown->second;
    }
  }
  return result;
}

std::optional<std::string> perf_detectort::growth_limited(
  const perf_patht &counter,
  const std::set<irep_idt> &growing) const
{
  // Evidence of growth: a callee that increases the field must not also
  // reset it, decrease it (a push and a pop, or a buffer that is flushed),
  // or compare it with a constant capacity (a fixed buffer).
  for(const auto &name : growing)
  {
    const function_summaryt *summary = context.body_summary(name);
    if(summary == nullptr || summary->grown_fields.count(counter) == 0)
      continue;
    if(summary->reset_fields.count(counter) != 0)
      return "`" + id2string(name) + "` also resets the size it increases";
    if(summary->shrunk_fields.count(counter) != 0)
      return "`" + id2string(name) + "` also decreases the size it increases";
    if(summary->bounded_fields.count(counter) != 0)
    {
      return "`" + id2string(name) +
             "` compares the size it increases with a constant capacity";
    }
  }
  return {};
}

void perf_detectort::detect_f4_edit(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  // A call whose cost is linear in a size field of its argument's object
  // (it moves the elements after an insertion point), where the loop
  // increases that size: e.g. inserting into a sorted array one element at
  // a time.
  const irep_idt callee = perf_callee_name(call->call_function());
  const function_summaryt *summary = context.body_summary(callee);
  if(summary == nullptr || perf_library_effects(callee).has_value())
    return;
  const auto &arguments = call->call_arguments();
  for(const auto &counter : summary->cost.paths)
  {
    const auto field = counter.last_field();
    if(!field.has_value() || counter.parameter >= arguments.size())
      continue;
    const exprt &target = arguments[counter.parameter];
    std::set<irep_idt> growing{callee};
    const auto grown = grown_in_loop(loop, target, counter, growing);
    if(!grown.has_value())
      continue;
    const std::string counter_text =
      caller_path_text(counter, context.to_string(target));
    if(!edited.insert({loop.header->location_number, counter_text}).second)
      return;
    perf_findingt record = make_record("F4", loop, call);
    if(const auto limited = growth_limited(counter, growing))
    {
      record.reason =
        "no evidence that `" + counter_text + "` grows: " + *limited;
      dropped.push_back(record);
      return;
    }
    // The object must be the same, and its size must not be reset (other
    // than by the calls that grow it).
    std::set<perf_fieldt> fields = counter.loaded_fields();
    fields.insert(*field);
    auto check = [&](interferencet &why)
    {
      if(value_invariant(loop, call, target, call, why))
        field_interference(loop, fields, &target, call, growing, why);
      return !why.found;
    };
    interferencet strict;
    if(!check(strict))
    {
      interferencet assumed;
      assumed.ignore_unknown_calls = true;
      if(!check(assumed))
      {
        record.reason =
          "the edited object may differ between iterations: " + strict.reason;
        dropped.push_back(record);
        return;
      }
      record.evidence = perf_evidencet::ASSUMED;
      for(const auto &name : assumed.assumed_callees)
      {
        record.notes.push_back(
          "assumes that `" + name + "` does not reset the object");
      }
    }
    if(summary->effects.unknown)
    {
      record.evidence = perf_evidencet::ASSUMED;
      record.notes.push_back(
        "assumes that `" + id2string(callee) +
        "` does not reset the object (it calls functions with unknown "
        "effects)");
    }
    record.notes.push_back(
      "the cost of `" + id2string(callee) + "` is linear in `" + counter_text +
      "` (from its summary), which grows by " + *grown +
      " per call in the loop");
    record.size_expression = "each call costs O(`" + counter_text +
                             "`) and the loop increases `" + counter_text +
                             "`: O(n^2) for n calls";
    record.fix =
      "add the elements without keeping the object ordered (or in place) "
      "and sort or rebuild it once after the loop";
    findings.push_back(record);
    return;
  }
}

bool perf_detectort::detect_f4_end_scan(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  // `strcpy(buf + strlen(buf), x)` and similar: the end of the buffer is
  // recomputed for every append.
  const irep_idt callee = perf_callee_name(call->call_function());
  const auto &arguments = call->call_arguments();
  if(
    arguments.empty() || arguments[0].type().id() != ID_pointer ||
    (!perf_library_string_overwrite(callee) &&
     perf_library_accumulator(callee) == nullptr))
  {
    return false;
  }
  const exprt &destination = skip_typecast(arguments[0]);
  if(destination.id() != ID_plus || destination.operands().size() != 2)
    return false;
  const exprt &base = skip_typecast(to_plus_expr(destination).op0());
  const exprt &offset = skip_typecast(to_plus_expr(destination).op1());
  for(const auto &t : loop.calls)
  {
    const perf_traversalt *traversal =
      perf_library_traversal(perf_callee_name(t->call_function()));
    if(
      traversal == nullptr || traversal->comparison ||
      traversal->arguments.size() != 1 || t->call_lhs() != offset ||
      t->call_arguments().empty() ||
      skip_typecast(t->call_arguments()[0]) != base)
    {
      continue;
    }
    perf_findingt record = make_record("F4", loop, call);
    interferencet why;
    if(!value_invariant(loop, call, base, call, why))
    {
      record.reason = "the buffer varies: " + why.reason;
      dropped.push_back(record);
      return true;
    }
    record.size_expression =
      "each append first scans `" + context.to_string(base) +
      "` to its end: O(n^2) characters read for n appended";
    record.fix =
      "keep a pointer to (or the length of) the end of the "
      "string instead of calling `" +
      id2string(perf_callee_name(t->call_function())) + "` before each append";
    record.notes.push_back(
      "end computed by `" + call_text(t) + "`" + perf_line_of(*t));
    findings.push_back(record);
    return true;
  }
  return false;
}

void perf_detectort::detect_f4_self_format(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_formattert &formatter)
{
  // `sprintf(buf, "%s...", buf, ...)`.
  const irep_idt callee = perf_callee_name(call->call_function());
  const auto &arguments = call->call_arguments();
  if(formatter.format + 1 >= arguments.size())
    return;
  const auto format = perf_string_literal(arguments[formatter.format]);
  const exprt &destination = skip_typecast(arguments[formatter.destination]);
  if(
    !format.has_value() || format->compare(0, 2, "%s") != 0 ||
    skip_typecast(arguments[formatter.format + 1]) != destination)
  {
    return;
  }
  perf_findingt record = make_record("F4", loop, call);
  interferencet why;
  if(!value_invariant(loop, call, destination, call, why))
  {
    record.reason = "the buffer varies: " + why.reason;
    dropped.push_back(record);
    return;
  }
  record.size_expression =
    "each call copies all of `" + context.to_string(destination) +
    "` onto itself: O(n^2) characters copied for n appended";
  record.fix =
    "keep the current length and print at the end of the "
    "buffer (the return value of " +
    id2string(callee) +
    " is the length written); copying a buffer onto itself "
    "is also undefined behaviour";
  findings.push_back(record);
}

std::optional<std::string> perf_detectort::f4_buffer_reset(
  const loop_contextt &loop,
  const exprt &target) const
{
  const exprt &base = skip_typecast(target);
  for(const auto &t : loop.memory_writes)
  {
    const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
    bool resets = false;
    if(lhs.id() == ID_dereference)
    {
      const exprt &p = skip_typecast(to_dereference_expr(lhs).pointer());
      resets = p == base;
      if(p.id() == ID_plus && p.operands().size() == 2)
      {
        const auto offset =
          numeric_cast<mp_integer>(skip_typecast(to_plus_expr(p).op1()));
        resets = offset.has_value() && *offset == 0 &&
                 skip_typecast(to_plus_expr(p).op0()) == base;
      }
    }
    else if(lhs.id() == ID_index && base.id() == ID_address_of)
    {
      const auto index = numeric_cast<mp_integer>(to_index_expr(lhs).index());
      resets = index.has_value() && *index == 0 &&
               to_address_of_expr(base).object().id() == ID_index &&
               to_index_expr(to_address_of_expr(base).object()).array() ==
                 to_index_expr(lhs).array();
    }
    if(resets)
      return "the buffer is reset in the loop" + perf_line_of(*t);
  }
  return {};
}

std::optional<std::string> perf_detectort::f4_buffer_calls(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const exprt &target,
  bool rebound,
  std::set<std::string> &assumed) const
{
  // A local variable that only holds what the accumulating calls return,
  // and whose value is never stored or passed to a call with unknown effects:
  // other code cannot reach the buffer.
  const exprt &base = skip_typecast(target);
  std::optional<irep_idt> private_target;
  if(
    rebound && base.id() == ID_symbol &&
    !context.is_global(to_symbol_expr(base).identifier()) &&
    !context.is_dirty(to_symbol_expr(base).identifier()) &&
    escaped_values.count(to_symbol_expr(base).identifier()) == 0)
  {
    private_target = to_symbol_expr(base).identifier();
  }
  for(const auto &t : loop.calls)
  {
    if(t == call)
      continue;
    const irep_idt name = perf_callee_name(t->call_function());
    const auto &args = t->call_arguments();
    if(
      perf_library_string_overwrite(name) && !args.empty() &&
      args[0].type().id() == ID_pointer &&
      skip_typecast(args[0]).id() != ID_plus &&
      context.may_alias(t, args[0], target))
    {
      return "the buffer may be reset in the loop by `" + id2string(name) +
             "`" + perf_line_of(*t);
    }
    if(
      (name == "free" || name == "g_free" || name == "xmlFree") &&
      !args.empty() && skip_typecast(args[0]) == base)
    {
      return "the buffer is freed in the loop" + perf_line_of(*t);
    }
    if(!context.call_effects(t).unknown)
      continue;
    for(const auto &argument : args)
    {
      if(
        argument.type().id() == ID_pointer &&
        (private_target.has_value()
           ? has_symbol_expr(argument, *private_target, false)
           : context.may_alias(t, argument, target)))
      {
        assumed.insert(name.empty() ? "<function pointer>" : id2string(name));
      }
    }
  }
  return {};
}

/// Set the cost and fix of \p record, an F4 finding for a call of a library
/// function that accumulates (\p kind) into \p target_text.
static void f4_library_texts(
  perf_accumulationt kind,
  const std::string &target_text,
  perf_findingt &record)
{
  switch(kind)
  {
  case perf_accumulationt::STRING_APPEND:
    record.size_expression = "each call scans `" + target_text +
                             "` to its end: O(n^2) characters read for n "
                             "appended";
    record.fix =
      "keep a pointer to (or the length of) the end of the string "
      "and append there";
    break;
  case perf_accumulationt::STRING_CONCAT_NEW:
    record.size_expression = "each call copies all of `" + target_text +
                             "` into a new string: O(n^2) characters copied "
                             "for n appended";
    record.fix =
      "append into a growing buffer (e.g. a GString or a buffer "
      "with a length and geometric growth)";
    break;
  case perf_accumulationt::LIST_APPEND:
    record.size_expression = "each call walks the list `" + target_text +
                             "` to its end: O(n^2) steps for n elements";
    record.fix =
      "keep a pointer to the tail, or prepend and reverse once "
      "after the loop";
    break;
  case perf_accumulationt::REALLOC:
    UNREACHABLE;
  }
}

void perf_detectort::detect_f4_library(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_accumulatort &accumulator)
{
  const auto &arguments = call->call_arguments();
  if(accumulator.target >= arguments.size())
    return;

  const exprt &target = arguments[accumulator.target];
  perf_findingt record = make_record("F4", loop, call);
  auto drop = [this, &record](const std::string &reason)
  {
    record.reason = reason;
    dropped.push_back(record);
  };

  interferencet strict;
  const bool rebound = assigned_only_from(loop, target, call);
  if(accumulator.kind == perf_accumulationt::STRING_CONCAT_NEW && !rebound)
  {
    drop("the result is not accumulated in the first argument");
    return;
  }
  if(
    rebound ? !lvalue_invariant(loop, call, target, strict)
            : !value_invariant(loop, call, target, call, strict))
  {
    drop("the target varies across iterations: " + strict.reason);
    return;
  }

  // Is the buffer reset (overwritten from its start, or freed) in the loop?
  if(const auto reset = f4_buffer_reset(loop, target))
  {
    drop(*reset);
    return;
  }
  std::set<std::string> assumed;
  if(const auto reset = f4_buffer_calls(loop, call, target, rebound, assumed))
  {
    drop(*reset);
    return;
  }
  if(!assumed.empty())
  {
    record.evidence = perf_evidencet::ASSUMED;
    for(const auto &name : assumed)
    {
      record.notes.push_back(
        "assumes that `" + name + "` does not reset the buffer");
    }
  }

  f4_library_texts(accumulator.kind, context.to_string(target), record);
  findings.push_back(record);
}

void perf_detectort::detect_f4(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  if(detect_f4_end_scan(loop, call))
    return;

  const irep_idt callee = perf_callee_name(call->call_function());
  if(const perf_formattert *formatter = perf_library_formatter(callee))
  {
    detect_f4_self_format(loop, call, *formatter);
    return;
  }

  const perf_accumulatort *accumulator = context.call_accumulator(callee);
  if(accumulator == nullptr)
  {
    if(!detect_f4_callee(loop, call))
      detect_f4_edit(loop, call);
  }
  else if(accumulator->kind == perf_accumulationt::REALLOC)
    detect_f4_realloc(loop, call, *accumulator);
  else
    detect_f4_library(loop, call, *accumulator);
}
