/*******************************************************************\

Module: Performance findings: function summaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: function summaries

#include "perf_summary.h"

#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <goto-programs/goto_functions.h>

#include <analyses/natural_loops.h>

#include "perf_function_context.h"
#include "perf_util.h"

#include <functional>

bool perf_analysed(const goto_functiont &goto_function)
{
  return goto_function.body_available() &&
         goto_function.body.instructions.size() <=
           perf_max_function_instructions;
}

/// Facts about one function body used to compute its summary.
struct body_factst
{
  struct call_sitet
  {
    irep_idt callee;
    /// The effect of writing through each argument.
    std::vector<perf_effectst> argument_writes;
    /// For each argument, the parameter whose object it points into, if it
    /// is exactly one.
    std::vector<std::optional<std::size_t>> pointer_parameter;
    /// For each argument, the parameter it is, if it is one.
    std::vector<std::optional<std::size_t>> value_parameter;
  };

  /// Where a returned pointer comes from.
  struct return_sourcet
  {
    enum class kindt
    {
      /// The unmodified value of a parameter.
      PARAMETER,
      /// A fresh allocation, or NULL.
      FRESH,
      /// The result of a call that is passed a parameter.
      CALL,
      /// Anything else.
      OTHER
    };
    kindt kind = kindt::OTHER;
    /// PARAMETER and CALL: the parameter.
    std::size_t parameter = 0;
    /// CALL: the callee and the index of the argument the parameter is
    /// passed as.
    irep_idt callee;
    std::size_t argument = 0;
  };

  perf_effectst own_effects;
  std::vector<return_sourcet> return_sources;
  std::vector<call_sitet> calls;
  /// Traversals by loops of the function itself.
  perf_traversalt own_traversal;
};

/// Find the loops of \p context's function that traverse a parameter.
static void
find_own_traversals(const function_contextt &context, perf_traversalt &dest)
{
  natural_loopst loops;
  loops(context.goto_function.body);
  std::set<std::size_t> seen;
  bool single_scan = false;
  bool comparison_scan = false;

  for(const auto &loop_entry : loops.loop_map)
  {
    const auto header = loop_entry.first;
    const auto &loop = loop_entry.second;

    std::set<irep_idt> assigned;
    for(const auto &t : loop)
    {
      if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
        assigned.insert(to_symbol_expr(t->assign_lhs()).identifier());
      else if(t->is_function_call() && t->call_lhs().id() == ID_symbol)
        assigned.insert(to_symbol_expr(t->call_lhs()).identifier());
    }

    std::set<std::size_t> traversed;
    std::set<std::size_t> walked;
    for(const auto &t : loop)
    {
      // Array scans: reads through a pointer that changes in the loop and
      // points into exactly one parameter's object.
      std::vector<exprt> dereferences;
      for(const auto &read : perf_read_expressions(*t))
        perf_collect_dereferences(read, dereferences);
      for(const auto &pointer : dereferences)
      {
        bool varies = false;
        for(const auto &id : find_symbol_identifiers(pointer))
          varies |= assigned.count(id) != 0;
        if(!varies)
          continue;
        const pointer_targetst target = context.targets(t, pointer);
        if(!target.unknown && target.parameters.size() == 1)
          traversed.insert(*target.parameters.begin());
      }

      // List walks: q = q->next, where q starts as a parameter.
      if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
      {
        const symbol_exprt &q = to_symbol_expr(t->assign_lhs());
        const exprt &rhs = skip_typecast(t->assign_rhs());
        if(
          q.type().id() == ID_pointer && rhs.id() == ID_member &&
          to_member_expr(rhs).struct_op().id() == ID_dereference &&
          skip_typecast(
            to_dereference_expr(to_member_expr(rhs).struct_op()).pointer()) ==
            q)
        {
          const pointer_targetst target = context.targets(header, q);
          if(target.parameters.size() == 1)
          {
            traversed.insert(*target.parameters.begin());
            walked.insert(*target.parameters.begin());
          }
        }
      }
    }

    // A length parameter: an integer parameter in an exit condition.
    std::set<std::size_t> length_parameters;
    for(const auto &t : loop)
    {
      if(!t->is_goto() || !t->has_condition())
        continue;
      bool exits = false;
      for(const auto &target : t->targets)
        exits |= !loop.contains(target);
      if(!exits)
        continue;
      for(const auto &id : find_symbol_identifiers(t->condition()))
      {
        const auto parameter = context.parameter_index.find(id);
        if(
          parameter != context.parameter_index.end() &&
          context.ns.lookup(id).type.id() != ID_pointer)
        {
          length_parameters.insert(parameter->second);
        }
      }
    }
    std::optional<std::size_t> length;
    if(length_parameters.size() == 1)
      length = *length_parameters.begin();

    for(const auto index : traversed)
    {
      const bool list = walked.count(index) != 0;
      if(seen.insert(index).second)
        dest.arguments.push_back({index, length, list});
      else if(list)
      {
        for(auto &argument : dest.arguments)
          argument.list |= argument.pointer == index;
      }
      dest.list |= list;
    }
    // A loop that scans two arguments in step is a comparison: it stops at
    // the first difference.
    if(traversed.size() == 1)
      single_scan = true;
    else if(traversed.size() >= 2)
      comparison_scan = true;
  }
  dest.comparison = comparison_scan && !single_scan;
}

/// Compute the facts about the body of \p context's function.
static body_factst compute_body_facts(const function_contextt &context)
{
  body_factst facts;
  const goto_programt &body = context.goto_function.body;
  forall_goto_program_instructions(t, body)
  {
    if(t->is_assign())
      facts.own_effects.join(context.lhs_effect(t, t->assign_lhs()));
    else if(t->is_function_call())
    {
      if(t->call_lhs().is_not_nil())
        facts.own_effects.join(context.lhs_effect(t, t->call_lhs()));
      body_factst::call_sitet call;
      call.callee = perf_callee_name(t->call_function());
      if(call.callee.empty())
        facts.own_effects.unknown = true;
      for(const auto &argument : t->call_arguments())
      {
        if(argument.type().id() == ID_pointer)
        {
          call.argument_writes.push_back(context.write_effect(t, argument));
          const pointer_targetst target = context.targets(t, argument);
          if(!target.unknown && target.parameters.size() == 1)
            call.pointer_parameter.push_back(*target.parameters.begin());
          else
            call.pointer_parameter.push_back({});
        }
        else
        {
          call.argument_writes.emplace_back();
          call.pointer_parameter.push_back({});
        }
        const exprt &value = skip_typecast(argument);
        std::optional<std::size_t> value_parameter;
        if(value.id() == ID_symbol)
        {
          const auto parameter =
            context.parameter_index.find(to_symbol_expr(value).identifier());
          if(parameter != context.parameter_index.end())
            value_parameter = parameter->second;
        }
        call.value_parameter.push_back(value_parameter);
      }
      facts.calls.push_back(std::move(call));
    }
    else if(t->is_other())
    {
      const irep_idt &statement = t->get_other().get_statement();
      if(statement == ID_printf || statement == ID_output)
        facts.own_effects.io = true;
      else if(
        statement == ID_array_set || statement == ID_array_copy ||
        statement == ID_array_replace)
      {
        facts.own_effects.join(
          context.write_effect(t, t->get_other().operands().front()));
      }
      else if(statement != ID_fence && statement != ID_expression)
        facts.own_effects.unknown = true;
    }
    else if(
      t->is_start_thread() || t->is_end_thread() || t->is_throw() ||
      t->is_catch())
    {
      facts.own_effects.unknown = true;
    }
  }
  find_own_traversals(context, facts.own_traversal);

  // Where returned pointers come from.
  std::map<irep_idt, std::vector<goto_programt::const_targett>> definitions;
  forall_goto_program_instructions(t, body)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    if(lhs != nullptr && lhs->id() == ID_symbol)
      definitions[to_symbol_expr(*lhs).identifier()].push_back(t);
  }
  using sourcet = body_factst::return_sourcet;
  std::set<irep_idt> visiting;
  std::function<void(const exprt &, std::size_t)> sources =
    [&](const exprt &value_full, std::size_t depth)
  {
    const exprt &value = skip_typecast(value_full);
    sourcet source;
    if(value.is_constant())
    {
      source.kind = sourcet::kindt::FRESH;
      facts.return_sources.push_back(source);
      return;
    }
    if(value.id() != ID_symbol || depth > 4)
    {
      facts.return_sources.push_back(source);
      return;
    }
    const irep_idt &id = to_symbol_expr(value).identifier();
    const auto definition = definitions.find(id);
    const auto parameter = context.parameter_index.find(id);
    if(definition == definitions.end())
    {
      if(parameter != context.parameter_index.end())
      {
        source.kind = sourcet::kindt::PARAMETER;
        source.parameter = parameter->second;
      }
      facts.return_sources.push_back(source);
      return;
    }
    if(!visiting.insert(id).second)
      return;
    for(const auto &t : definition->second)
    {
      if(t->is_assign())
      {
        sources(t->assign_rhs(), depth + 1);
        continue;
      }
      sourcet call_source;
      const irep_idt callee = perf_callee_name(t->call_function());
      const auto effects = perf_library_effects(callee);
      if(
        effects.has_value() && effects->allocates && !effects->unknown &&
        effects->written_arguments.empty())
      {
        call_source.kind = sourcet::kindt::FRESH;
      }
      else
      {
        const auto &arguments = t->call_arguments();
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          const exprt &argument = skip_typecast(arguments[i]);
          if(argument.id() != ID_symbol)
            continue;
          const auto p =
            context.parameter_index.find(to_symbol_expr(argument).identifier());
          if(p != context.parameter_index.end())
          {
            call_source.kind = sourcet::kindt::CALL;
            call_source.parameter = p->second;
            call_source.callee = callee;
            call_source.argument = i;
            break;
          }
        }
      }
      facts.return_sources.push_back(call_source);
    }
    visiting.erase(id);
  };
  forall_goto_program_instructions(t, body)
  {
    if(t->is_set_return_value() && t->return_value().type().id() == ID_pointer)
    {
      sources(t->return_value(), 0);
    }
  }
  return facts;
}

summariest perf_compute_summaries(
  const goto_functionst &goto_functions,
  const namespacet &ns)
{
  summariest summaries;
  std::map<irep_idt, body_factst> facts;
  for(const auto &entry : goto_functions.function_map)
  {
    if(!perf_analysed(entry.second))
      continue;
    function_contextt context{entry.first, entry.second, ns, summaries};
    facts.emplace(entry.first, compute_body_facts(context));
    summaries[entry.first].effects = facts[entry.first].own_effects;
  }

  auto callee_effects = [&summaries](const irep_idt &callee)
  {
    if(const auto library = perf_library_effects(callee))
      return *library;
    const auto summary = summaries.find(callee);
    if(summary != summaries.end())
      return summary->second.effects;
    perf_effectst unknown;
    unknown.unknown = true;
    return unknown;
  };

  // Effects: least fixpoint over the call graph.
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &entry : facts)
    {
      perf_effectst &effects = summaries[entry.first].effects;
      for(const auto &call : entry.second.calls)
      {
        if(call.callee.empty())
          continue;
        const perf_effectst callee = callee_effects(call.callee);
        perf_effectst effects_of_call;
        effects_of_call.io = callee.io;
        effects_of_call.allocates = callee.allocates;
        effects_of_call.unknown = callee.unknown;
        for(std::size_t i = 0; i < call.argument_writes.size(); ++i)
        {
          if(callee.writes_argument(i))
            effects_of_call.join(call.argument_writes[i]);
        }
        changed |= effects.join(effects_of_call);
      }
    }
  }

  // Traversals: functions that scan a parameter in a loop, or pass it to a
  // traversal. Wrappers of wrappers need more than one round. Only pure ones
  // are redundant traversals (F2); impure ones that also write through the
  // traversed argument are appenders (F4).
  for(const auto &entry : facts)
    summaries[entry.first].traversal = entry.second.own_traversal;
  for(std::size_t round = 0; round < 3; ++round)
  {
    for(const auto &entry : facts)
    {
      function_summaryt &summary = summaries[entry.first];
      std::set<std::size_t> known;
      for(const auto &argument : summary.traversal.arguments)
        known.insert(argument.pointer);
      bool any_comparison = summary.traversal.comparison;
      bool any_scan =
        !summary.traversal.arguments.empty() && !summary.traversal.comparison;
      for(const auto &call : entry.second.calls)
      {
        const perf_traversalt *callee = perf_library_traversal(call.callee);
        if(callee == nullptr && perf_library_effects(call.callee).has_value())
          continue;
        if(callee == nullptr)
        {
          const auto s = summaries.find(call.callee);
          if(s != summaries.end() && !s->second.traversal.arguments.empty())
            callee = &s->second.traversal;
        }
        if(callee == nullptr)
          continue;
        for(const auto &argument : callee->arguments)
        {
          if(argument.pointer >= call.pointer_parameter.size())
            continue;
          const auto parameter = call.pointer_parameter[argument.pointer];
          if(!parameter.has_value() || !known.insert(*parameter).second)
            continue;
          std::optional<std::size_t> length;
          if(
            argument.length.has_value() &&
            *argument.length < call.value_parameter.size())
          {
            length = call.value_parameter[*argument.length];
          }
          const bool list = callee->list || argument.list;
          summary.traversal.arguments.push_back({*parameter, length, list});
          summary.traversal.list |= list;
          if(callee->comparison)
            any_comparison = true;
          else
            any_scan = true;
        }
      }
      summary.traversal.comparison = any_comparison && !any_scan;
    }
  }

  // Functions that return (the start of) the object an argument points to.
  // Library functions do so if they append to or copy into their first
  // argument.
  auto returns_argument =
    [&summaries](const irep_idt &callee) -> std::optional<std::size_t>
  {
    if(
      perf_library_accumulator(callee) != nullptr ||
      perf_library_string_overwrite(callee))
    {
      return 0;
    }
    const auto summary = summaries.find(callee);
    if(summary == summaries.end())
      return {};
    return summary->second.returns_argument;
  };
  using sourcet = body_factst::return_sourcet;
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &entry : facts)
    {
      std::optional<std::size_t> result;
      bool valid = true;
      for(const auto &source : entry.second.return_sources)
      {
        if(source.kind == sourcet::kindt::FRESH)
          continue;
        std::optional<std::size_t> parameter;
        if(source.kind == sourcet::kindt::PARAMETER)
          parameter = source.parameter;
        else if(
          source.kind == sourcet::kindt::CALL &&
          returns_argument(source.callee) == source.argument)
        {
          parameter = source.parameter;
        }
        if(
          !parameter.has_value() || (result.has_value() && result != parameter))
        {
          valid = false;
          break;
        }
        result = parameter;
      }
      if(!valid)
        result.reset();
      auto &summary = summaries[entry.first];
      if(summary.returns_argument != result)
      {
        // Only grow from "unknown" to a parameter, to guarantee termination.
        if(!summary.returns_argument.has_value())
        {
          summary.returns_argument = result;
          changed = true;
        }
      }
    }
  }
  return summaries;
}
