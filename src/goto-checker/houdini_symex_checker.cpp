/*******************************************************************\

Module: Goto Checker using Multi-Path Symbolic Execution and Houdini

Author: Kiro

\*******************************************************************/

/// \file
/// Goto Checker using Multi-Path Symbolic Execution, with the candidate
/// invariants of a front-end decided by Houdini

#include "houdini_symex_checker.h"

#include <util/cprover_prefix.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/simplify_expr.h>
#include <util/symbol.h>
#include <util/ui_message.h>

#include <goto-programs/goto_model.h>

#include <goto-symex/ssa_step.h>
#include <solvers/prop/literal_expr.h>
#include <solvers/prop/prop_conv_solver.h>

const char *const houdini_symex_checkert::candidate_prefix =
  "candidate invariant: ";
const char *const houdini_reachability_prefix = "reachability of ";

const char *const houdini_symex_checkert::candidate_symbol_prefix =
  CPROVER_PREFIX "candidate$";

houdini_symex_checkert::houdini_symex_checkert(
  const optionst &options,
  ui_message_handlert &ui_message_handler,
  abstract_goto_modelt &goto_model)
  : multi_path_symex_checkert(options, ui_message_handler, goto_model)
{
}

std::string
houdini_symex_checkert::candidate_of(const property_infot &info) const
{
  const std::string &description = id2string(info.description);
  const std::string prefix = candidate_prefix;
  if(description.rfind(prefix, 0) == 0)
    return description.substr(prefix.size());
  // An assertion !on || c whose description a later pass did not keep:
  // the candidate is that of its variable on. (Properties of other
  // instructions, such as the unwinding assertions of recursive calls,
  // are none.)
  if(!info.pc->has_condition())
    return {};
  const exprt &condition = info.pc->condition();
  if(
    condition.id() != ID_or || condition.operands().size() != 2 ||
    condition.operands()[0].id() != ID_not ||
    to_not_expr(condition.operands()[0]).op().id() != ID_symbol)
  {
    return {};
  }
  const irep_idt &id =
    to_symbol_expr(to_not_expr(condition.operands()[0]).op()).identifier();
  const symbolt *symbol;
  if(
    id2string(id).rfind(candidate_symbol_prefix, 0) != 0 ||
    ns.lookup(id, symbol))
  {
    return {};
  }
  return id2string(symbol->pretty_name);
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
  if(result == decision_proceduret::resultt::D_ERROR)
    solver_failed = true;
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
  for(const auto &id : goals)
    properties.at(id).status = property_statust::UNKNOWN;
  // Each solve drops the candidates of all the properties that its model
  // fails, and the solves that follow look for the others' failures: the
  // fewer properties a model fails, the more solves Houdini needs. The
  // solver's decisions therefore try to fail each property first (a
  // heuristic only: which candidates Houdini keeps, the greatest
  // fixpoint, does not depend on the models; this also applies to the
  // reachability goals of --houdini-vacuity).
  if(
    auto *const prop_conv = dynamic_cast<prop_conv_solvert *>(
      &property_decider.get_decision_procedure()))
  {
    for(const auto &id : goals)
    {
      const exprt goal = property_decider.goal_condition(id);
      if(goal.id() == ID_literal)
        prop_conv->set_polarity(to_literal_expr(goal).get_literal(), true);
    }
  }
  // After each solve, the candidates whose properties fail in its model are
  // dropped, and the next solve assumes only the others. A property that
  // fails under more candidates fails under fewer too: the properties found
  // failing stay failed, and the next solves look for the others only. Once
  // a solve finds none, each kept candidate holds wherever it is asserted,
  // assuming the kept candidates: they are the greatest fixpoint, which
  // rounds that decided all properties again after their drops found too,
  // with solves that found the same failures again.
  std::unordered_set<irep_idt> updated;
  std::size_t dropped = 0;
  std::size_t solves = 0;
  const auto drop_failed = [&]()
  {
    for(const auto &entry : properties)
    {
      if(entry.second.status != property_statust::FAIL)
        continue;
      const auto candidate = kept.find(candidate_of(entry.second));
      if(candidate == kept.end() || !candidate->second)
        continue;
      candidate->second = false;
      ++dropped;
      log.debug() << "Houdini, solve " << solves << ": " << entry.first
                  << " fails, dropping " << candidate->first << messaget::eom;
    }
  };
  while(true)
  {
    ++solves;
    const auto result = solve_once(properties, updated);
    drop_failed();
    if(result != decision_proceduret::resultt::D_SATISFIABLE)
      break;
    pop_if_pushed();
  }
  if(solver_failed)
  {
    // (the candidates found failing are dropped: they fail under fewer
    // candidates too; the properties not found failing are errors, see
    // update_properties_status_from_goals)
    log.error() << "Houdini: the solver failed (" << dropped
                << " candidate invariants dropped), the properties not "
                   "found failing are undecided"
                << messaget::eom;
  }
  else
  {
    log.status() << "Houdini: " << dropped
                 << " candidate invariants dropped in " << solves << " solves"
                 << messaget::eom;
  }
  if(!solver_failed && options.get_bool_option("houdini-vacuity"))
    decide_reachability(properties);
  for(const auto &id : goals)
  {
    // (the reachability goals are decided)
    const std::string &d = id2string(properties.at(id).description);
    if(!solver_failed && d.rfind(houdini_reachability_prefix, 0) != 0)
      properties.at(id).status = property_statust::UNKNOWN;
  }
  // (the candidates of loops that the instrumentation left without their
  // contracts, such as loops that DFCC does not take for loops, have no
  // properties: they are not counted, the loops are unwound)
  std::unordered_set<std::string> asserted;
  for(const auto &property : properties)
  {
    const std::string candidate = candidate_of(property.second);
    if(!candidate.empty())
      asserted.insert(candidate);
  }
  std::size_t count = 0;
  std::size_t used = 0;
  for(const auto &entry : kept)
  {
    if(asserted.count(entry.first) == 0)
      continue;
    ++used;
    count += entry.second ? 1 : 0;
  }
  log.status() << "Houdini: " << count << " of " << used
               << " candidate invariants kept" << messaget::eom;
  if(used != kept.size())
  {
    log.status() << "Houdini: " << kept.size() - used
                 << " candidate invariants unused (their loops have no "
                    "contracts after the instrumentation)"
                 << messaget::eom;
  }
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
      // (after a failed solve, which decides no more: what the solve
      // under the kept candidates would find)
      if(solver_failed)
        property.second.status = property_statust::PASS;
    }
  }
}

/// The reachability goals (--houdini-vacuity) are not properties of the
/// program: once decided (see decide_reachability, which tags their
/// descriptions), they pass. While the solver decides the other
/// properties, they are failed (the solver's models may reach them: their
/// status may only grow from UNKNOWN or stay FAIL).
static void
set_decided_reachability_goals(propertiest &properties, property_statust status)
{
  const std::string prefix = houdini_reachability_prefix;
  for(auto &property : properties)
  {
    const std::string &description = id2string(property.second.description);
    if(
      description.rfind(prefix, 0) == 0 &&
      description.find(" (") != std::string::npos)
    {
      property.second.status = status;
    }
  }
}

void houdini_symex_checkert::decide_properties(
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
      // (no candidate can make a property unreachable: the reachability
      // goals are decided, and not properties)
      const std::string prefix = houdini_reachability_prefix;
      for(auto &property : properties)
      {
        const std::string &d = id2string(property.second.description);
        if(d.rfind(prefix, 0) == 0 && d.find(" (") == std::string::npos)
        {
          property.second.description = d + " (no candidates)";
          property.second.status = property_statust::FAIL;
        }
      }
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
  if(solver_failed || !has_properties_to_check(properties))
    return;
  if(
    solve_once(properties, result.updated_properties) ==
    decision_proceduret::resultt::D_SATISFIABLE)
  {
    result.progress = incremental_goto_checkert::resultt::progresst::FOUND_FAIL;
  }
}

void houdini_symex_checkert::run_property_decider(
  incremental_goto_checkert::resultt &result,
  propertiest &properties,
  std::chrono::duration<double> solver_runtime)
{
  set_decided_reachability_goals(properties, property_statust::FAIL);
  decide_properties(result, properties, solver_runtime);
  set_decided_reachability_goals(properties, property_statust::PASS);
}

void houdini_symex_checkert::decide_reachability(propertiest &properties)
{
  messaget log(ui_message_handler);
  stack_decision_proceduret &solver = property_decider.get_decision_procedure();
  const std::string prefix = houdini_reachability_prefix;
  // the goals, by the property they are for
  std::map<irep_idt, irep_idt> goal_of;
  for(const auto &id : property_decider.goal_property_ids())
  {
    const std::string &description = id2string(properties.at(id).description);
    if(description.rfind(prefix, 0) == 0)
      goal_of.emplace(id, description.substr(prefix.size()));
  }
  // the goals that some model reaches: one solve per newly reached set
  std::set<std::string> kept_set;
  for(const auto &entry : kept)
  {
    if(entry.second)
      kept_set.insert(entry.first);
  }
  // (with_candidates: those of on are assumed, the others negated)
  auto reached_under = [&](
                         std::set<irep_idt> pending,
                         bool with_candidates,
                         const std::set<std::string> &on)
  {
    std::set<irep_idt> result;
    while(!pending.empty())
    {
      exprt::operandst goals;
      for(const auto &id : pending)
        goals.push_back(property_decider.goal_condition(id));
      std::vector<exprt> assumptions{solver.handle(disjunction(goals))};
      if(with_candidates)
      {
        for(const auto &candidate : candidates)
        {
          assumptions.push_back(
            on.count(candidate.first) != 0
              ? candidate.second
              : exprt{not_exprt{candidate.second}});
        }
      }
      solver.push(assumptions);
      const decision_proceduret::resultt r = solver();
      if(r == decision_proceduret::resultt::D_ERROR)
        solver_failed = true;
      const bool sat = r == decision_proceduret::resultt::D_SATISFIABLE;
      std::set<irep_idt> now;
      if(sat)
      {
        for(const auto &id : pending)
        {
          if(solver.get(property_decider.goal_condition(id)).is_true())
            now.insert(id);
        }
      }
      solver.pop();
      if(now.empty())
        break;
      for(const auto &id : now)
      {
        result.insert(id);
        pending.erase(id);
      }
    }
    return result;
  };
  auto reached = [&](const std::set<irep_idt> &pending, bool with_candidates)
  { return reached_under(pending, with_candidates, kept_set); };
  std::set<irep_idt> all;
  for(const auto &entry : goal_of)
    all.insert(entry.first);
  const std::set<irep_idt> with = reached(all, true);
  std::set<irep_idt> unreached;
  for(const auto &id : all)
  {
    if(with.count(id) == 0)
      unreached.insert(id);
  }
  const std::set<irep_idt> without = reached(unreached, false);
  if(solver_failed)
  {
    log.error() << "Houdini vacuity: the solver failed, which properties are "
                   "reachable is undecided"
                << messaget::eom;
    return;
  }
  std::size_t vacuous = 0;
  // (the goals that symex found no path to have no goal)
  for(auto &property : properties)
  {
    const std::string &description = id2string(property.second.description);
    if(
      description.rfind(prefix, 0) == 0 && goal_of.count(property.first) == 0 &&
      description.find(" (") == std::string::npos)
    {
      property.second.description = description + " (not reached)";
      const auto original = properties.find(description.substr(prefix.size()));
      if(original != properties.end())
      {
        log.warning() << "property " << original->first << " ("
                      << original->second.description
                      << ") holds vacuously: symex reaches it on no path"
                      << messaget::eom;
      }
    }
  }
  for(const auto &entry : goal_of)
  {
    auto &goal = properties.at(entry.first);
    goal.status = property_statust::FAIL;
    goal.description = id2string(goal.description) +
                       (with.count(entry.first) != 0 ? " (reached)"
                        : without.count(entry.first) != 0
                          ? " (not reached under the kept candidates)"
                          : " (not reached)");
    if(with.count(entry.first) != 0)
      continue;
    const auto property = properties.find(entry.second);
    if(property == properties.end())
      continue;
    if(without.count(entry.first) != 0)
    {
      ++vacuous;
      log.warning() << "property " << entry.second << " ("
                    << property->second.description
                    << ") holds vacuously: the kept candidates make it "
                       "unreachable"
                    << messaget::eom;
      // which candidates (a minimal set, for the first properties: one
      // solve per candidate)
      if(vacuous <= 5 && !solver_failed)
      {
        std::set<std::string> core{kept_set};
        for(const auto &c : kept_set)
        {
          std::set<std::string> without_c{core};
          without_c.erase(c);
          if(reached_under({entry.first}, true, without_c).empty())
          {
            if(solver_failed)
              break;
            core = std::move(without_c);
          }
        }
        for(const auto &c : core)
          log.warning() << "  because of: " << c << messaget::eom;
      }
      property->second.description =
        id2string(property->second.description) +
        " (vacuous: unreachable under the kept candidates)";
    }
    else
    {
      log.warning() << "property " << entry.second << " ("
                    << property->second.description
                    << ") holds vacuously: it is unreachable" << messaget::eom;
      property->second.description =
        id2string(property->second.description) + " (unreachable)";
    }
  }
  log.status() << "Houdini vacuity: " << vacuous << " of " << goal_of.size()
               << " properties unreachable because of the kept candidates, "
               << unreached.size() - vacuous << " unreachable anyway"
               << messaget::eom;
}

/// Whether \p function_id is the program's (not of CPROVER, the library or
/// a front-end's runtime).
static bool
is_program_function(const goto_modelt &goto_model, const irep_idt &function_id)
{
  const std::string &id = id2string(function_id);
  if(
    id.rfind(CPROVER_PREFIX, 0) == 0 ||
    id.find("cprover/") != std::string::npos)
    return false;
  const symbolt *symbol = goto_model.symbol_table.lookup(function_id);
  return symbol != nullptr &&
         id2string(symbol->location.get_file()).rfind("<builtin", 0) != 0;
}

void add_houdini_reachability_goals(goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  const std::string candidate = houdini_symex_checkert::candidate_prefix;
  for(auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_program_function(goto_model, f.first))
      continue;
    goto_programt &body = f.second.body;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(!it->is_assert())
        continue;
      const std::string comment =
        id2string(it->source_location().get_comment());
      if(comment.rfind(candidate, 0) == 0)
        continue;
      // (an assertion of false, such as an error label's, holds only where
      // it is not reached: its unreachability is its proof)
      if(simplify_expr(it->condition(), ns).is_false())
        continue;
      source_locationt location = it->source_location();
      // (label_properties replaces a nil location, and its class with it)
      if(location.is_nil())
      {
        location = source_locationt{};
        location.set_function(f.first);
      }
      location.set_property_class("reachability");
      location.set_comment(houdini_reachability_prefix);
      goto_programt::instructiont goal =
        goto_programt::make_assertion(false_exprt{}, location);
      body.insert_before_swap(it, goal);
      ++it; // (the assertion)
    }
    body.update();
  }
}

void name_houdini_reachability_goals(goto_modelt &goto_model)
{
  for(auto &f : goto_model.goto_functions.function_map)
  {
    goto_programt &body = f.second.body;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(
        !it->is_assert() ||
        it->source_location().get_property_class() != "reachability")
      {
        continue;
      }
      const auto next = std::next(it);
      if(next == body.instructions.end() || !next->is_assert())
        continue;
      it->source_location_nonconst().set_comment(
        houdini_reachability_prefix +
        id2string(next->source_location().get_property_id()));
    }
  }
}
