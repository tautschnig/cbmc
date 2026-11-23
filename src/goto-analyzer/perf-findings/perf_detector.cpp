/*******************************************************************\

Module: Performance findings: loop footprints and detectors

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: loop footprints, side conditions, and the driver of
/// the detectors for one function

#include "perf_detector.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "perf_library.h"
#include "perf_util.h"

/// Objects known to have a size of at most this many bytes are not
/// considered worth a finding: traversing them costs a constant.
static const std::size_t small_object_bytes = 64;

/// Loops with at most this many iterations (a constant) are not reported.
static const mp_integer small_trip_count = 64;

loop_contextt perf_detectort::make_loop_context(
  goto_programt::const_targett header,
  const natural_loopst::loopt &loop) const
{
  loop_contextt result;
  result.header = header;
  result.loop = &loop;
  auto add_write = [&result](goto_programt::const_targett t, const exprt &lhs)
  {
    if(lhs.is_nil())
      return;
    if(lhs.id() == ID_symbol)
      result.assigned.insert(to_symbol_expr(lhs).identifier());
    else
    {
      const exprt &root = perf_lhs_root(lhs);
      if(root.id() == ID_symbol)
        result.partially_assigned.insert(to_symbol_expr(root).identifier());
      result.memory_writes.push_back(t);
    }
  };
  for(const auto &t : loop)
  {
    if(t->is_assign())
      add_write(t, t->assign_lhs());
    else if(t->is_function_call())
    {
      add_write(t, t->call_lhs());
      result.calls.push_back(t);
    }
    else if(t->is_decl())
      result.declared.insert(t->decl_symbol().identifier());
    else if(t->is_other())
    {
      const irep_idt &statement = t->get_other().get_statement();
      if(
        statement != ID_fence && statement != ID_expression &&
        statement != ID_printf && statement != ID_output)
      {
        result.unhandled.push_back(t);
      }
    }
    else if(t->is_start_thread() || t->is_throw() || t->is_catch())
      result.unhandled.push_back(t);

    for(const auto &successor : context.goto_function.body.get_successors(t))
    {
      if(successor == header)
      {
        result.latches.push_back(t);
        break;
      }
    }
  }
  return result;
}

void perf_detectort::compute_escaped()
{
  const goto_programt &body = context.goto_function.body;
  // Copies between local pointers, `x = e`: if x escapes, so do the
  // variables in e.
  std::vector<std::pair<irep_idt, find_symbols_sett>> copies;
  auto add_values = [this](const exprt &expr)
  {
    for(const auto &id : find_symbol_identifiers(expr))
    {
      if(!context.is_global(id))
        escaped_values.insert(id);
    }
  };
  forall_goto_program_instructions(t, body)
  {
    if(t->is_function_call())
    {
      const irep_idt callee = perf_callee_name(t->call_function());
      const perf_effectst effects = context.call_effects(callee);
      const auto &arguments = t->call_arguments();
      const bool accumulating = perf_library_accumulator(callee) != nullptr;
      for(std::size_t i = 0; i < arguments.size(); ++i)
      {
        if(
          arguments[i].type().id() == ID_pointer && effects.unknown &&
          !(accumulating && i == 0))
        {
          add_values(arguments[i]);
        }
      }
      if(t->call_lhs().is_not_nil() && t->call_lhs().id() != ID_symbol)
        add_values(t->call_lhs());
      if(!effects.unknown)
        continue;
      for(const auto &argument : t->call_arguments())
      {
        if(argument.type().id() != ID_pointer)
          continue;
        for(const auto &object : context.targets(t, argument).objects)
          escaped.insert(object);
      }
    }
    else if(t->is_assign() && t->assign_rhs().type().id() == ID_pointer)
    {
      const exprt &root = perf_lhs_root(t->assign_lhs());
      if(
        root.id() == ID_symbol &&
        !context.is_global(to_symbol_expr(root).identifier()) &&
        t->assign_lhs().id() == ID_symbol)
      {
        copies.emplace_back(
          to_symbol_expr(root).identifier(),
          find_symbol_identifiers(t->assign_rhs()));
        continue;
      }
      add_values(t->assign_rhs());
      for(const auto &object : context.targets(t, t->assign_rhs()).objects)
        escaped.insert(object);
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &copy : copies)
    {
      if(escaped_values.count(copy.first) == 0)
        continue;
      for(const auto &id : copy.second)
      {
        if(!context.is_global(id))
          changed |= escaped_values.insert(id).second;
      }
    }
  }
}

void perf_detectort::object_interference(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &pointer,
  goto_programt::const_targett skip,
  interferencet &result) const
{
  const pointer_targetst target = context.targets(at, pointer);
  const std::optional<irep_idt> base = perf_pointer_base(pointer);
  const std::string text = "`" + context.to_string(pointer) + "`";

  for(const auto &t : loop.memory_writes)
  {
    if(t == skip)
      continue;
    const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
    const exprt &root = perf_lhs_root(lhs);
    bool may_write = false;
    bool direct = false;
    bool entry_alias_only = false;
    if(root.id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(root).identifier();
      if(target.objects.count(identifier) != 0)
        may_write = true;
      else if(context.is_global(identifier))
        may_write = target.unknown || target.foreign;
      else if(context.is_dirty(identifier))
        may_write = target.unknown;
      direct = base.has_value() && *base == identifier && t->is_assign();
    }
    else if(root.id() == ID_dereference)
    {
      const exprt &written = to_dereference_expr(root).pointer();
      may_write = context.may_alias(t, written, pointer);
      entry_alias_only =
        may_write && !context.local_may_alias.aliases(t, written, pointer) &&
        !context.targets(t, written).unknown && !target.unknown;
      direct = t->is_assign() && base.has_value() &&
               perf_pointer_base(written) == base;
    }
    else
      may_write = true;

    if(may_write)
    {
      result.add(
        "`" + context.to_string(lhs) + "`" + perf_line_of(*t) +
          " may modify the object " + text + " points to" +
          (entry_alias_only ? " (if both pointed to the same object on entry)"
                            : ""),
        direct);
    }
  }

  for(const auto &t : loop.calls)
  {
    if(t == skip)
      continue;
    const irep_idt callee = perf_callee_name(t->call_function());
    const perf_effectst effects = context.call_effects(callee);
    const std::string callee_text =
      callee.empty() ? "a function pointer" : "`" + id2string(callee) + "`";
    if(effects.unknown)
    {
      bool reachable = target.unknown || target.foreign || target.heap;
      for(const auto &object : target.objects)
        reachable |= context.is_global(object) || escaped.count(object) != 0;
      // A callee that is passed a pointer that may point to the object is not
      // assumed to leave it alone; only indirect reachability (through
      // globals or escaped pointers) is.
      bool passed = false;
      for(const auto &argument : t->call_arguments())
      {
        if(argument.type().id() == ID_pointer)
          passed |= context.local_may_alias.aliases(t, argument, pointer);
      }
      if(!reachable && !passed)
        continue;
      if(result.ignore_unknown_calls && !passed)
      {
        result.assumed_callees.insert(
          callee.empty() ? "<function pointer>" : id2string(callee));
      }
      else
      {
        result.add(
          "call to " + callee_text + perf_line_of(*t) +
            " with unknown effects may modify the object " + text +
            " points to",
          false);
      }
      continue;
    }
    const auto &arguments = t->call_arguments();
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      if(
        effects.writes_argument(i) && arguments[i].type().id() == ID_pointer &&
        context.may_alias(t, arguments[i], pointer))
      {
        result.add(
          callee_text + perf_line_of(*t) + " writes through argument " +
            std::to_string(i + 1) + ", which may point to the object " + text +
            " points to",
          false);
      }
    }
  }
}

bool perf_detectort::address_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &object,
  goto_programt::const_targett skip,
  interferencet &result) const
{
  if(object.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(object).identifier();
    if(loop.declared.count(identifier) != 0)
    {
      result.add(
        "`" + context.to_string(object) + "` is declared in the loop", false);
      return false;
    }
    return true;
  }
  if(object.id() == ID_index)
  {
    const index_exprt &index = to_index_expr(object);
    return address_invariant(loop, at, index.array(), skip, result) &&
           value_invariant(loop, at, index.index(), skip, result);
  }
  if(object.id() == ID_member)
  {
    return address_invariant(
      loop, at, to_member_expr(object).struct_op(), skip, result);
  }
  if(object.id() == ID_dereference)
  {
    return value_invariant(
      loop, at, to_dereference_expr(object).pointer(), skip, result);
  }
  if(object.id() == ID_string_constant)
    return true;
  if(object.id() == ID_typecast)
  {
    return address_invariant(
      loop, at, to_typecast_expr(object).op(), skip, result);
  }
  result.add(
    "cannot show that the address of `" + context.to_string(object) +
      "` is loop invariant",
    false);
  return false;
}

bool perf_detectort::value_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &expr,
  goto_programt::const_targett skip,
  interferencet &result) const
{
  if(expr.is_constant() || expr.id() == ID_string_constant)
    return true;
  if(expr.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(expr).identifier();
    if(
      loop.assigned.count(identifier) != 0 ||
      loop.partially_assigned.count(identifier) != 0 ||
      loop.declared.count(identifier) != 0)
    {
      result.add(
        "`" + context.to_string(expr) + "` is assigned in the loop", false);
      return false;
    }
    if(
      expr.type().id() != ID_code &&
      (context.is_global(identifier) || context.is_dirty(identifier)))
    {
      interferencet local;
      local.ignore_unknown_calls = result.ignore_unknown_calls;
      object_interference(loop, at, address_of_exprt{expr}, skip, local);
      result.assumed_callees.insert(
        local.assumed_callees.begin(), local.assumed_callees.end());
      if(local.found)
      {
        result.add(local.reason, local.direct_writes_only);
        return false;
      }
    }
    return true;
  }
  if(expr.id() == ID_address_of)
  {
    return address_invariant(
      loop, at, to_address_of_expr(expr).object(), skip, result);
  }
  if(expr.id() == ID_dereference)
  {
    const exprt &pointer = to_dereference_expr(expr).pointer();
    if(!value_invariant(loop, at, pointer, skip, result))
      return false;
    interferencet local;
    local.ignore_unknown_calls = result.ignore_unknown_calls;
    object_interference(loop, at, pointer, skip, local);
    result.assumed_callees.insert(
      local.assumed_callees.begin(), local.assumed_callees.end());
    if(local.found)
    {
      result.add(local.reason, local.direct_writes_only);
      return false;
    }
    return true;
  }
  if(expr.id() == ID_side_effect || expr.id() == ID_nondet_symbol)
  {
    result.add("non-deterministic value", false);
    return false;
  }
  for(const auto &op : expr.operands())
  {
    if(!value_invariant(loop, at, op, skip, result))
      return false;
  }
  return true;
}

/// \return true if \p lvalue (with typecasts stripped) denotes the same
///   storage in every iteration of \p loop; its value may change
bool perf_detectort::lvalue_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett at,
  const exprt &lvalue,
  interferencet &result) const
{
  const exprt &e = skip_typecast(lvalue);
  if(e.id() == ID_symbol)
    return address_invariant(loop, at, e, at, result);
  if(e.id() == ID_member)
    return lvalue_invariant(loop, at, to_member_expr(e).struct_op(), result);
  if(e.id() == ID_index)
  {
    return lvalue_invariant(loop, at, to_index_expr(e).array(), result) &&
           value_invariant(loop, at, to_index_expr(e).index(), at, result);
  }
  if(e.id() == ID_dereference)
  {
    return value_invariant(
      loop, at, to_dereference_expr(e).pointer(), at, result);
  }
  result.add("`" + context.to_string(e) + "` is not a variable", false);
  return false;
}

bool perf_detectort::executed_every_iteration(
  const loop_contextt &loop,
  goto_programt::const_targett t) const
{
  if(t == loop.header)
    return true;
  // Is there a path from the header back to the header that avoids t?
  std::set<goto_programt::const_targett, goto_programt::target_less_than>
    visited;
  std::vector<goto_programt::const_targett> work{loop.header};
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    for(const auto &successor :
        context.goto_function.body.get_successors(current))
    {
      if(successor == loop.header)
        return false;
      if(
        successor == t || !loop.contains(successor) ||
        !visited.insert(successor).second)
      {
        continue;
      }
      work.push_back(successor);
    }
  }
  return true;
}

bool perf_detectort::continues_iterating(
  const loop_contextt &loop,
  goto_programt::const_targett t) const
{
  // Is the header reachable from t within the loop?
  std::set<goto_programt::const_targett, goto_programt::target_less_than>
    visited;
  std::vector<goto_programt::const_targett> work{t};
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    for(const auto &successor :
        context.goto_function.body.get_successors(current))
    {
      if(successor == loop.header)
        return true;
      if(!loop.contains(successor) || !visited.insert(successor).second)
        continue;
      work.push_back(successor);
    }
  }
  return false;
}

bool perf_detectort::live_after(
  const loop_contextt &loop,
  const irep_idt &identifier) const
{
  if(context.is_global(identifier) || context.is_dirty(identifier))
    return true;
  std::set<goto_programt::const_targett, goto_programt::target_less_than>
    visited;
  std::vector<goto_programt::const_targett> work;
  for(const auto &t : *loop.loop)
  {
    for(const auto &successor : context.goto_function.body.get_successors(t))
    {
      if(!loop.contains(successor) && visited.insert(successor).second)
        work.push_back(successor);
    }
  }
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    if(perf_reads(*current, identifier))
      return true;
    if(perf_kills(*current, identifier))
      continue;
    for(const auto &successor :
        context.goto_function.body.get_successors(current))
    {
      if(visited.insert(successor).second)
        work.push_back(successor);
    }
  }
  return false;
}

std::string perf_detectort::iterations(
  const loop_contextt &loop,
  std::optional<goto_programt::const_targett> call,
  const std::string &operation) const
{
  // The exit condition closest to the header.
  std::optional<goto_programt::const_targett> best;
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition() || t->condition().is_true())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    if(!exits)
      continue;
    if(!best.has_value() || t->location_number < (*best)->location_number)
    {
      best = t;
    }
  }
  if(!best.has_value())
    return "unknown (no conditional exit)";
  exprt condition = (*best)->condition();
  condition = condition.id() == ID_not ? to_not_expr(condition).op()
                                       : exprt{not_exprt{condition}};
  std::string text = context.to_string(condition);
  if(call.has_value() && (*call)->call_lhs().is_not_nil())
  {
    const std::string result = context.to_string((*call)->call_lhs());
    const auto position = text.find(result);
    if(position != std::string::npos)
    {
      text.replace(position, result.size(), operation);
      return "while " + text + " (the bound is the traversal itself: O(n^2))";
    }
  }
  return "while " + text;
}

/// \return the number of iterations of \p loop if it is a counting loop
///   with constant bounds, `for(v = k; v < c; v++)`, else an empty optional
std::optional<mp_integer>
perf_detectort::constant_trip_count(const loop_contextt &loop) const
{
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    if(!exits)
      continue;
    // The loop continues while `condition` holds.
    const exprt &guard = t->condition();
    if(guard.id() != ID_not)
      continue;
    const exprt &condition = to_not_expr(guard).op();
    if(
      condition.id() != ID_lt && condition.id() != ID_le &&
      condition.id() != ID_notequal)
    {
      continue;
    }
    const exprt &lhs = skip_typecast(to_binary_expr(condition).lhs());
    const auto bound =
      numeric_cast<mp_integer>(skip_typecast(to_binary_expr(condition).rhs()));
    if(lhs.id() != ID_symbol || !bound.has_value())
      continue;
    const irep_idt &variable = to_symbol_expr(lhs).identifier();
    // Only incremented by one in the loop.
    bool increments = false;
    bool other = false;
    for(const auto &u : *loop.loop)
    {
      const exprt *written = u->is_assign()          ? &u->assign_lhs()
                             : u->is_function_call() ? &u->call_lhs()
                                                     : nullptr;
      if(
        written == nullptr || written->id() != ID_symbol ||
        to_symbol_expr(*written).identifier() != variable)
      {
        continue;
      }
      const exprt &rhs = u->is_assign() ? skip_typecast(u->assign_rhs()) : lhs;
      const auto one =
        rhs.id() == ID_plus && rhs.operands().size() == 2
          ? numeric_cast<mp_integer>(skip_typecast(to_plus_expr(rhs).op1()))
          : std::optional<mp_integer>{};
      if(
        one.has_value() && *one == 1 &&
        skip_typecast(to_plus_expr(rhs).op0()) == lhs)
      {
        increments = true;
      }
      else
        other = true;
    }
    if(!increments || other || context.is_dirty(variable))
      continue;
    // Initialised to a constant just before the loop.
    auto before = loop.header;
    for(int i = 0;
        i < 4 && before != context.goto_function.body.instructions.begin();
        ++i)
    {
      --before;
      if(
        before->is_assign() && before->assign_lhs() == lhs &&
        !loop.contains(before))
      {
        const auto start =
          numeric_cast<mp_integer>(skip_typecast(before->assign_rhs()));
        if(!start.has_value())
          break;
        mp_integer count = *bound - *start;
        if(condition.id() == ID_le)
          count += 1;
        return count < 0 ? mp_integer{0} : count;
      }
    }
  }
  return {};
}

bool perf_detectort::compiler_may_hoist(const loop_contextt &loop) const
{
  if(!loop.memory_writes.empty() || !loop.unhandled.empty())
    return false;
  for(const auto &t : loop.calls)
  {
    if(!context.call_effects(perf_callee_name(t->call_function())).is_pure())
      return false;
  }
  return true;
}

std::optional<bool> perf_detectort::small_object(
  goto_programt::const_targett t,
  const exprt &pointer,
  const std::optional<exprt> &length) const
{
  if(length.has_value())
  {
    const auto value = numeric_cast<mp_integer>(skip_typecast(*length));
    if(value.has_value() && *value <= small_object_bytes)
      return true;
  }
  const pointer_targetst target = context.targets(t, pointer);
  if(target.unknown || target.heap || !target.parameters.empty())
    return false;
  for(const auto &global : target.global_pointers)
  {
    if(!context.is_short_literal_pointer(global, small_object_bytes))
      return false;
  }
  for(const auto &object : target.objects)
  {
    const typet &type = context.ns.lookup(object).type;
    if(type.id() != ID_array)
      return false;
    const auto size = pointer_offset_size(type, context.ns);
    if(!size.has_value() || size->get() > small_object_bytes)
      return false;
  }
  return true;
}

bool perf_detectort::assigned_only_from(
  const loop_contextt &loop,
  const exprt &variable,
  goto_programt::const_targett call) const
{
  const exprt &var = skip_typecast(variable);
  const exprt &result = call->call_lhs();
  if(result.is_nil())
    return false;
  if(result == var)
    return true;
  // The results of this call and of other calls that reallocate or extend
  // the same variable (e.g. two realloc calls on different paths).
  std::set<exprt> derived{result};
  for(const auto &t : loop.calls)
  {
    if(
      t != call && t->call_lhs().is_not_nil() && !t->call_arguments().empty() &&
      skip_typecast(t->call_arguments().front()) == var)
    {
      const irep_idt name = perf_callee_name(t->call_function());
      const perf_effectst effects = context.call_effects(name);
      if(
        perf_library_accumulator(name) != nullptr ||
        (effects.allocates && !effects.unknown && effects.writes_argument(0)))
      {
        derived.insert(t->call_lhs());
      }
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &t : *loop.loop)
    {
      if(
        t->is_assign() && t->assign_lhs().id() == ID_symbol &&
        derived.count(skip_typecast(t->assign_rhs())) != 0)
      {
        changed |= derived.insert(t->assign_lhs()).second;
      }
    }
  }
  bool found = false;
  for(const auto &t : *loop.loop)
  {
    if(t->is_assign() && t->assign_lhs() == var)
    {
      if(derived.count(skip_typecast(t->assign_rhs())) == 0)
        return false;
      found = true;
    }
    else if(t->is_function_call() && t->call_lhs() == var && t != call)
      return false;
  }
  return found;
}

std::string perf_detectort::call_text(goto_programt::const_targett call) const
{
  const irep_idt callee = perf_callee_name(call->call_function());
  const symbolt *symbol = nullptr;
  std::string text;
  if(callee.empty())
    text = context.to_string(call->call_function());
  else if(!context.ns.lookup(callee, symbol))
    text = id2string(symbol->base_name);
  else
    text = id2string(callee);
  text += '(';
  bool first = true;
  for(const auto &argument : call->call_arguments())
  {
    if(!first)
      text += ", ";
    first = false;
    text += context.to_string(argument);
  }
  return text + ')';
}

perf_findingt perf_detectort::make_record(
  const char *finding_class,
  const loop_contextt &loop,
  goto_programt::const_targett site) const
{
  perf_findingt record;
  record.finding_class = finding_class;
  record.function = context.function_id;
  record.loop_location = loop.header->source_location();
  record.site_location = site->source_location();
  if(site->is_function_call())
  {
    record.callee = perf_callee_name(site->call_function());
    record.operation = call_text(site);
  }
  return record;
}

void perf_detectort::operator()()
{
  natural_loops(context.goto_function.body);
  if(natural_loops.loop_map.empty())
    return;
  compute_escaped();

  for(const auto &loop : natural_loops.loop_map)
  {
    for(const auto &t : loop.second)
    {
      auto entry = innermost.find(t);
      if(
        entry == innermost.end() ||
        natural_loops.loop_map.at(entry->second).size() > loop.second.size())
      {
        innermost[t] = loop.first;
      }
    }
  }

  for(const auto &loop_entry : natural_loops.loop_map)
  {
    // `do { ... } while(0)`, as used in macros, has a back edge that is
    // never taken.
    bool iterates = false;
    for(const auto &t : loop_entry.second)
    {
      if(
        t->is_goto() && t->get_target() == loop_entry.first &&
        !simplify_expr(t->condition(), context.ns).is_false())
      {
        iterates = true;
      }
    }
    if(!iterates)
      continue;
    ++loops;
    const loop_contextt loop =
      make_loop_context(loop_entry.first, loop_entry.second);
    const std::size_t first_finding = findings.size();
    for(const auto &call : loop.calls)
    {
      if(innermost.at(call) != loop.header)
        continue;
      detect_f2(loop, call);
      detect_f4(loop, call);
    }
    detect_f1(loop);

    // A loop with a small constant number of iterations saves only a
    // constant amount of work.
    const auto trip_count = constant_trip_count(loop);
    if(
      trip_count.has_value() && *trip_count <= small_trip_count &&
      findings.size() > first_finding)
    {
      for(auto it = findings.begin() + first_finding; it != findings.end();
          ++it)
      {
        it->reason =
          "the loop runs at most " + integer2string(*trip_count) + " times";
        dropped.push_back(*it);
      }
      findings.resize(first_finding);
    }
  }
}
