/*******************************************************************\

Module: Goto Checker using Multi-Path Symbolic Execution and Houdini

Author: Kiro

\*******************************************************************/

/// \file
/// Goto Checker using Multi-Path Symbolic Execution, with the candidate
/// invariants of a front-end decided by Houdini

#include "houdini_symex_checker.h"

#include <util/cprover_prefix.h>
#include <util/namespace.h>
#include <util/symbol.h>
#include <util/ui_message.h>

#include <goto-symex/ssa_step.h>

const char *const houdini_symex_checkert::candidate_prefix =
  "candidate invariant: ";
const char *const houdini_symex_checkert::candidate_symbol_prefix =
  CPROVER_PREFIX "candidate$";

houdini_symex_checkert::houdini_symex_checkert(
  const optionst &options,
  ui_message_handlert &ui_message_handler,
  abstract_goto_modelt &goto_model)
  : multi_path_symex_checkert(options, ui_message_handler, goto_model)
{
}

std::string houdini_symex_checkert::candidate_of(const property_infot &info)
{
  const std::string &description = id2string(info.description);
  const std::string prefix = candidate_prefix;
  return description.rfind(prefix, 0) == 0 ? description.substr(prefix.size())
                                           : std::string{};
}

void houdini_symex_checkert::find_candidates()
{
  // The (only) assignment of each candidate's variable: its initialisation
  // with a nondeterministic value.
  const std::string prefix = candidate_symbol_prefix;
  stack_decision_proceduret &solver = property_decider.get_decision_procedure();
  for(const auto &step : equation.SSA_steps)
  {
    if(!step.is_assignment())
      continue;
    const std::string object = id2string(step.ssa_lhs.get_object_name());
    if(object.rfind(prefix, 0) != 0)
      continue;
    const symbolt *symbol;
    if(ns.lookup(object, symbol))
      continue;
    const std::string candidate = id2string(symbol->pretty_name);
    if(candidates.count(candidate) == 0)
    {
      candidates.emplace(candidate, solver.handle(step.ssa_lhs));
      kept.emplace(candidate, true);
    }
  }
}

void houdini_symex_checkert::pop_if_pushed()
{
  if(!pushed)
    return;
  property_decider.get_decision_procedure().pop();
  pushed = false;
}

decision_proceduret::resultt houdini_symex_checkert::solve_once(
  propertiest &properties,
  std::unordered_set<irep_idt> &updated_properties)
{
  stack_decision_proceduret &solver = property_decider.get_decision_procedure();
  // The goals to check and the candidates, as assumptions. (The goals'
  // disjunction is converted and frozen here, before the solver may
  // simplify: a later round may convert it again, from the cache.)
  exprt::operandst goals;
  for(const auto &id : property_decider.goal_property_ids())
  {
    if(is_property_to_check(properties.at(id).status))
      goals.push_back(property_decider.goal_condition(id));
  }
  std::vector<exprt> assumptions{solver.handle(disjunction(goals))};
  for(const auto &candidate : candidates)
  {
    assumptions.push_back(
      kept.at(candidate.first) ? candidate.second
                               : exprt{not_exprt{candidate.second}});
  }
  solver.push(assumptions);
  const decision_proceduret::resultt result = property_decider.solve();
  property_decider.update_properties_status_from_goals(
    properties, updated_properties, result, true);
  pushed = true;
  // (the model stays for the trace until the next solve)
  if(result != decision_proceduret::resultt::D_SATISFIABLE)
    pop_if_pushed();
  return result;
}

void houdini_symex_checkert::houdini(propertiest &properties)
{
  messaget log(ui_message_handler);
  const std::vector<irep_idt> goals = property_decider.goal_property_ids();
  for(std::size_t round = 1;; ++round)
  {
    // All properties with goals are decided again: with fewer candidates
    // assumed, a property that held may fail.
    for(const auto &id : goals)
      properties.at(id).status = property_statust::UNKNOWN;
    std::unordered_set<irep_idt> updated;
    while(solve_once(properties, updated) ==
          decision_proceduret::resultt::D_SATISFIABLE)
    {
      pop_if_pushed();
    }
    std::size_t dropped = 0;
    for(const auto &property : properties)
    {
      const std::string candidate = candidate_of(property.second);
      const auto entry = kept.find(candidate);
      if(
        property.second.status == property_statust::FAIL &&
        entry != kept.end() && entry->second)
      {
        entry->second = false;
        ++dropped;
      }
    }
    log.status() << "Houdini round " << round << ": " << dropped
                 << " candidate invariants dropped" << messaget::eom;
    if(dropped == 0)
      break;
  }
  for(const auto &id : goals)
    properties.at(id).status = property_statust::UNKNOWN;
  std::size_t count = 0;
  for(const auto &entry : kept)
    count += entry.second ? 1 : 0;
  log.status() << "Houdini: " << count << " of " << kept.size()
               << " candidate invariants kept" << messaget::eom;
  // The properties of the dropped candidates (whose variables are false)
  // hold vacuously: say so.
  for(auto &property : properties)
  {
    const std::string candidate = candidate_of(property.second);
    const auto entry = kept.find(candidate);
    if(entry != kept.end() && !entry->second)
    {
      property.second.description =
        "candidate invariant (dropped, not an invariant): " + candidate;
    }
  }
}

void houdini_symex_checkert::run_property_decider(
  incremental_goto_checkert::resultt &result,
  propertiest &properties,
  std::chrono::duration<double> solver_runtime)
{
  pop_if_pushed();
  if(!houdini_done)
  {
    houdini_done = true;
    find_candidates();
    if(candidates.empty())
    {
      multi_path_symex_checkert::run_property_decider(
        result, properties, solver_runtime);
      return;
    }
    houdini(properties);
  }
  else if(candidates.empty())
  {
    multi_path_symex_checkert::run_property_decider(
      result, properties, solver_runtime);
    return;
  }
  if(!has_properties_to_check(properties))
    return;
  if(
    solve_once(properties, result.updated_properties) ==
    decision_proceduret::resultt::D_SATISFIABLE)
  {
    result.progress = incremental_goto_checkert::resultt::progresst::FOUND_FAIL;
  }
}
