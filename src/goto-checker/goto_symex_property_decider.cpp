/*******************************************************************\

Module: Property Decider for Goto-Symex

Author: Daniel Kroening, Peter Schrammel

\*******************************************************************/

/// \file
/// Property Decider for Goto-Symex

#include "goto_symex_property_decider.h"

#include <util/ui_message.h>

#include <goto-symex/solver_hardness.h>
#include <solvers/prop/prop.h> // IWYU pragma: keep

goto_symex_property_decidert::goto_symex_property_decidert(
  const optionst &options,
  ui_message_handlert &ui_message_handler,
  symex_target_equationt &equation,
  const namespacet &ns)
  : options(options), ui_message_handler(ui_message_handler), equation(equation)
{
  solver_factoryt solvers(
    options,
    ns,
    ui_message_handler,
    ui_message_handler.get_ui() == ui_message_handlert::uit::XML_UI);
  solver = solvers.get_solver();
}

exprt goto_symex_property_decidert::goalt::as_expr() const
{
  exprt::operandst conjuncts;
  conjuncts.reserve(instances.size());
  for(const auto &inst : instances)
    conjuncts.push_back(inst->cond_handle);
  return conjunction(conjuncts);
}

void goto_symex_property_decidert::
  update_properties_goals_from_symex_target_equation(propertiest &properties)
{
  goal_map.clear();

  for(symex_target_equationt::SSA_stepst::iterator it =
        equation.SSA_steps.begin();
      it != equation.SSA_steps.end();
      ++it)
  {
    if(it->is_assert())
    {
      const irep_idt &property_id = it->property_id;
      CHECK_RETURN(!property_id.empty());

      // consider goal instance if it is in the given properties
      auto property_pair_it = properties.find(property_id);
      if(
        property_pair_it != properties.end() &&
        is_property_to_check(property_pair_it->second.status))
      {
        // it's going to be checked, but we don't know the status yet
        property_pair_it->second.status |= property_statust::UNKNOWN;
        goal_map[id2string(property_id)].instances.push_back(it);
      }
    }
  }
}

void goto_symex_property_decidert::convert_goals()
{
  for(auto &goal_pair : goal_map)
  {
    // Our goal is to falsify a property, i.e., we will
    // add the negation of the property as goal.
    goal_pair.second.condition = solver->decision_procedure().handle(
      not_exprt(goal_pair.second.as_expr()));
  }
}

void goto_symex_property_decidert::add_constraint_from_goals(
  std::function<bool(const irep_idt &)> select_property)
{
  exprt::operandst disjuncts;
  decision_proceduret &decision_procedure = solver->decision_procedure();

  for(const auto &goal_pair : goal_map)
  {
    if(select_property(goal_pair.first) && goal_pair.second.condition != false)
    {
      disjuncts.push_back(goal_pair.second.condition);
    }
  }

  // this is 'false' if there are no disjuncts
  exprt goal_disjunction = disjunction(disjuncts);
  decision_procedure.set_to_true(goal_disjunction);

  with_solver_hardness(decision_procedure, [](solver_hardnesst &hardness) {
    // SSA expr and involved steps have already been collected
    // in symex_target_equationt::convert_assertions
    exprt ssa_expr_unused;
    std::vector<goto_programt::const_targett> involved_steps_unused;
    hardness.register_assertion_ssas(ssa_expr_unused, involved_steps_unused);
  });
}

decision_proceduret::resultt goto_symex_property_decidert::solve()
{
  return solver->decision_procedure()();
}

bool goto_symex_property_decidert::solve_goals_individually(
  propertiest &properties,
  std::unordered_set<irep_idt> &updated_properties,
  messaget &log,
  const std::function<std::size_t(bool)> &refine)
{
  stack_decision_proceduret &dp = solver->decision_procedure();
  // The goal of the previous call was satisfiable: its assumption stayed in
  // place so that the caller could build a trace from the model.
  if(isolated_goal_pushed)
  {
    dp.pop();
    isolated_goal_pushed = false;
  }
  for(auto &goal_pair : goal_map)
  {
    auto &status = properties.at(goal_pair.first).status;
    if(!is_property_to_check(status))
      continue;
    log.status() << "Solving property " << goal_pair.first << " in isolation"
                 << messaget::eom;
    dp.push({goal_pair.second.condition});
    decision_proceduret::resultt dec_result = dp();
    while(dec_result == decision_proceduret::resultt::D_SATISFIABLE && refine)
    {
      // The constraints that refine adds hold for every goal: add them
      // outside the goal's context (constraints added in it would be
      // conditional on the goal), from the model, which popping keeps.
      dp.pop();
      const std::size_t added = refine(false);
      dp.push({goal_pair.second.condition});
      if(added == 0)
        break;
      log.statistics() << "Refinement: added " << added
                       << " constraints violated by the model" << messaget::eom;
      dec_result = dp();
    }
    switch(dec_result)
    {
    case decision_proceduret::resultt::D_SATISFIABLE:
      status |= property_statust::FAIL;
      updated_properties.insert(goal_pair.first);
      // Keep the assumption, and so the model, until the next call: the
      // caller builds the trace of this property from it.
      isolated_goal_pushed = true;
      return true;
    case decision_proceduret::resultt::D_UNSATISFIABLE:
      status |= property_statust::PASS;
      updated_properties.insert(goal_pair.first);
      break;
    case decision_proceduret::resultt::D_ERROR:
      status |= property_statust::ERROR;
      updated_properties.insert(goal_pair.first);
      break;
    }
    dp.pop();
  }
  return false;
}

stack_decision_proceduret &
goto_symex_property_decidert::get_decision_procedure() const
{
  return solver->decision_procedure();
}

boolbvt &goto_symex_property_decidert::get_boolbv_decision_procedure() const
{
  return solver->boolbv_decision_procedure();
}

symex_target_equationt &goto_symex_property_decidert::get_equation() const
{
  return equation;
}

void goto_symex_property_decidert::update_properties_status_from_goals(
  propertiest &properties,
  std::unordered_set<irep_idt> &updated_properties,
  decision_proceduret::resultt dec_result,
  bool set_pass) const
{
  switch(dec_result)
  {
  case decision_proceduret::resultt::D_SATISFIABLE:
    for(auto &goal_pair : goal_map)
    {
      auto &status = properties.at(goal_pair.first).status;
      if(
        solver->decision_procedure().get(goal_pair.second.condition) == true &&
        status != property_statust::FAIL)
      {
        status |= property_statust::FAIL;
        updated_properties.insert(goal_pair.first);
      }
    }
    break;
  case decision_proceduret::resultt::D_UNSATISFIABLE:
    if(!set_pass)
      break;

    for(auto &property_pair : properties)
    {
      if(property_pair.second.status == property_statust::UNKNOWN)
      {
        property_pair.second.status |= property_statust::PASS;
        updated_properties.insert(property_pair.first);
      }
    }
    break;
  case decision_proceduret::resultt::D_ERROR:
    for(auto &property_pair : properties)
    {
      if(property_pair.second.status == property_statust::UNKNOWN)
      {
        property_pair.second.status |= property_statust::ERROR;
        updated_properties.insert(property_pair.first);
      }
    }
    break;
  }
}
