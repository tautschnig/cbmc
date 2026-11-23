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

#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

#include <functional>

/// \return true if \p expr multiplies a variable by a small constant
///   factor (not an element size) or shifts it left, as capacity doubling
///   does
static bool scales_variable(const exprt &expr)
{
  if(expr.id() == ID_mult || expr.id() == ID_shl)
  {
    bool has_variable = false;
    bool has_factor = expr.id() == ID_shl;
    for(const auto &op : expr.operands())
    {
      const exprt &o = skip_typecast(op);
      if(o.is_constant())
      {
        const auto value = numeric_cast<mp_integer>(o);
        has_factor |= value.has_value() && *value >= 2 && *value <= 4 &&
                      o.find(ID_C_c_sizeof_type).is_nil();
      }
      else if(!find_symbols(o).empty())
        has_variable = true;
    }
    if(has_variable && has_factor)
      return true;
  }
  for(const auto &op : expr.operands())
  {
    if(scales_variable(op))
      return true;
  }
  return false;
}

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
          if(scales_variable(rhs))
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

void perf_detectort::detect_f4_appender(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  // A function with a body that walks a list argument (or scans a string
  // argument) and writes through it, called on the same object in every
  // iteration: e.g. `list = append(list, x)` where append walks to the end.
  const irep_idt callee = perf_callee_name(call->call_function());
  const function_summaryt *summary = context.body_summary(callee);
  if(
    summary == nullptr || summary->traversal.arguments.empty() ||
    perf_library_effects(callee).has_value())
  {
    return;
  }
  const auto &arguments = call->call_arguments();
  for(const auto &traversed : summary->traversal.arguments)
  {
    if(
      traversed.pointer >= arguments.size() ||
      !summary->effects.writes_argument(traversed.pointer))
    {
      continue;
    }
    const exprt &target = arguments[traversed.pointer];
    const bool list = summary->traversal.list && traversed.list;
    if(small_object(call, target, {}).value_or(false))
      continue;
    interferencet why;
    // `p = f(p, ...)` accumulates only if f returns the start of the object,
    // not a pointer to its end (as in `end = stpcpy(end, x)`).
    const bool rebound = summary->returns_argument == traversed.pointer &&
                         assigned_only_from(loop, target, call) &&
                         lvalue_invariant(loop, call, target, why);
    // Either the result is assigned back (`list = append(list, x)`), or the
    // callee walks a list argument and writes through it, and only through
    // it. (Scanning an array argument and writing through it, called with
    // the same array in each iteration, is often a store at an offset.)
    const bool known_writer =
      !summary->effects.unknown &&
      summary->effects.written_arguments.count(traversed.pointer) != 0;
    const bool invariant = !rebound && known_writer && list &&
                           value_invariant(loop, call, target, call, why);
    if(!rebound && !invariant)
      continue;
    perf_findingt record = make_record("F4", loop, call);
    record.notes.push_back(
      "`" + id2string(callee) + "` traverses its argument " +
      std::to_string(traversed.pointer + 1) +
      (summary->effects.unknown ? " and may write anything"
                                : " and writes through it") +
      " (inferred from its body)");
    if(summary->effects.unknown)
      record.evidence = perf_evidencet::ASSUMED;
    const std::string target_text = context.to_string(target);
    if(list)
    {
      record.size_expression = "each call walks the list `" + target_text +
                               "` that the loop extends: O(n^2) steps for n "
                               "elements";
      record.fix = "keep a pointer to the tail and append there";
    }
    else
    {
      record.size_expression = "each call scans `" + target_text +
                               "`, which the loop extends: O(n^2) for n "
                               "appended";
      record.fix =
        "keep the end (or length) of the accumulated object and "
        "append there";
    }
    findings.push_back(record);
    return;
  }
}

void perf_detectort::detect_f4(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  const irep_idt callee = perf_callee_name(call->call_function());
  const auto &arguments = call->call_arguments();

  // `strcpy(buf + strlen(buf), x)` and similar: the end of the buffer is
  // recomputed for every append.
  if(
    !arguments.empty() && arguments[0].type().id() == ID_pointer &&
    (perf_library_string_overwrite(callee) ||
     perf_library_accumulator(callee) != nullptr))
  {
    const exprt &destination = skip_typecast(arguments[0]);
    if(destination.id() == ID_plus && destination.operands().size() == 2)
    {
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
          return;
        }
        record.size_expression =
          "each append first scans `" + context.to_string(base) +
          "` to its end: O(n^2) characters read for n appended";
        record.fix =
          "keep a pointer to (or the length of) the end of the "
          "string instead of calling `" +
          id2string(perf_callee_name(t->call_function())) +
          "` before each append";
        record.notes.push_back(
          "end computed by `" + call_text(t) + "`" + perf_line_of(*t));
        findings.push_back(record);
        return;
      }
    }
  }

  // `sprintf(buf, "%s...", buf, ...)`.
  if(const perf_formattert *formatter = perf_library_formatter(callee))
  {
    if(formatter->format + 1 < arguments.size())
    {
      const auto format = perf_string_literal(arguments[formatter->format]);
      const exprt &destination =
        skip_typecast(arguments[formatter->destination]);
      if(
        format.has_value() && format->compare(0, 2, "%s") == 0 &&
        skip_typecast(arguments[formatter->format + 1]) == destination)
      {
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
    }
    return;
  }

  const perf_accumulatort *accumulator = perf_library_accumulator(callee);
  if(accumulator == nullptr)
  {
    detect_f4_appender(loop, call);
    return;
  }
  if(accumulator->kind == perf_accumulationt::REALLOC)
  {
    detect_f4_realloc(loop, call, *accumulator);
    return;
  }
  if(accumulator->target >= arguments.size())
    return;

  const exprt &target = arguments[accumulator->target];
  perf_findingt record = make_record("F4", loop, call);
  auto drop = [this, &record](const std::string &reason)
  {
    record.reason = reason;
    dropped.push_back(record);
  };

  interferencet strict;
  const bool rebound = assigned_only_from(loop, target, call);
  if(accumulator->kind == perf_accumulationt::STRING_CONCAT_NEW && !rebound)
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

  // Is the buffer reset (overwritten from its start) in the loop?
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
    {
      drop("the buffer is reset in the loop" + perf_line_of(*t));
      return;
    }
  }
  // A local variable that only holds what the accumulating calls return,
  // and whose value is never stored or passed to a call with unknown effects:
  // other code cannot reach the buffer.
  std::optional<irep_idt> private_target;
  if(
    rebound && base.id() == ID_symbol &&
    !context.is_global(to_symbol_expr(base).identifier()) &&
    !context.is_dirty(to_symbol_expr(base).identifier()) &&
    escaped_values.count(to_symbol_expr(base).identifier()) == 0)
  {
    private_target = to_symbol_expr(base).identifier();
  }
  std::set<std::string> assumed;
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
      drop(
        "the buffer may be reset in the loop by `" + id2string(name) + "`" +
        perf_line_of(*t));
      return;
    }
    if(
      (name == "free" || name == "g_free" || name == "xmlFree") &&
      !args.empty() && skip_typecast(args[0]) == base)
    {
      drop("the buffer is freed in the loop" + perf_line_of(*t));
      return;
    }
    const perf_effectst effects = context.call_effects(name);
    if(effects.unknown)
    {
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

  const std::string target_text = context.to_string(target);
  switch(accumulator->kind)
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
  findings.push_back(record);
}
