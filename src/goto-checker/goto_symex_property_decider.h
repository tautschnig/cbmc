/*******************************************************************\

Module: Property Decider for Goto-Symex

Author: Daniel Kroening, Peter Schrammel

\*******************************************************************/

/// \file
/// Property Decider for Goto-Symex

#ifndef CPROVER_GOTO_CHECKER_GOTO_SYMEX_PROPERTY_DECIDER_H
#define CPROVER_GOTO_CHECKER_GOTO_SYMEX_PROPERTY_DECIDER_H

#include <goto-symex/symex_target_equation.h>

#include "properties.h"
#include "solver_factory.h"

#include <functional>

class ui_message_handlert;

/// Provides management of goal variables that encode properties
class goto_symex_property_decidert
{
public:
  goto_symex_property_decidert(
    const optionst &options,
    ui_message_handlert &ui_message_handler,
    symex_target_equationt &equation,
    const namespacet &ns);

  /// Get the conditions for the properties from the equation
  /// and collect all 'instances' of the properties in the `goal_map`
  void
  update_properties_goals_from_symex_target_equation(propertiest &properties);

  /// Convert the instances of a property into a goal variable
  void convert_goals();

  /// Add disjunction of negated selected properties to the equation
  void add_constraint_from_goals(
    std::function<bool(const irep_idt &property_id)> select_property);

  /// Calls solve() on the solver instance
  decision_proceduret::resultt solve();

  /// Decides each goal in ITS OWN solver query
  /// (check-sat-assuming over the goal's condition literal):
  /// unrelated properties' negations stay out of scope, which
  /// keeps quantifier-heavy encodings tractable -- N sites in one
  /// query can be unsolvable while every site is trivial alone
  /// (E-matching poisoning is structural, not formula size).
  /// Sets FAIL/PASS/ERROR per goal from its own query result, until a goal
  /// is satisfiable: then its assumption stays in place, so that the model
  /// (and so its trace) is that of this goal, until the next call, which
  /// continues with the remaining goals. \p refine, if set, adds
  /// constraints violated by a model and returns their number (see
  /// run_property_decider). \return whether a goal was satisfiable
  bool solve_goals_individually(
    propertiest &properties,
    std::unordered_set<irep_idt> &updated_properties,
    messaget &log,
    const std::function<std::size_t(bool)> &refine);

  const optionst &get_options() const
  {
    return options;
  }

  /// The goal variable of property \p property_id (see convert_goals).
  exprt goal_condition(const irep_idt &property_id) const
  {
    return goal_map.at(id2string(property_id)).condition;
  }

  /// The IDs of the properties that have goals (those that the equation
  /// does not decide).
  std::vector<irep_idt> goal_property_ids() const
  {
    std::vector<irep_idt> ids;
    for(const auto &goal_pair : goal_map)
      ids.push_back(goal_pair.first);
    return ids;
  }

  /// Returns the solver instance
  stack_decision_proceduret &get_decision_procedure() const;

  /// Returns the solver instance
  boolbvt &get_boolbv_decision_procedure() const;

  /// Return the equation associated with this instance
  symex_target_equationt &get_equation() const;

  /// Update the property status from the truth value of the goal variable
  /// \param [inout] properties: The status is updated in this data structure
  /// \param [inout] updated_properties: The set of property IDs of
  ///   updated properties
  /// \param dec_result: The result returned by the solver
  /// \param set_pass: If true then update UNKNOWN properties to PASS
  ///   if the solver returns UNSATISFIABLE
  void update_properties_status_from_goals(
    propertiest &properties,
    std::unordered_set<irep_idt> &updated_properties,
    decision_proceduret::resultt dec_result,
    bool set_pass = true) const;
protected:
  const optionst &options;
  ui_message_handlert &ui_message_handler;
  symex_target_equationt &equation;
  std::unique_ptr<solver_factoryt::solvert> solver;

  struct goalt
  {
    /// A property holds if all instances of it are true
    std::vector<symex_target_equationt::SSA_stepst::iterator> instances;

    /// The goal variable
    exprt condition;

    exprt as_expr() const;
  };

  /// Maintains the relation between a property ID and the corresponding goal
  /// variable that encodes the negation of the conjunction of the instances of
  /// the property. Uses `std::string` to maintain consistent (lexicographic)
  /// ordering as we iterate over this map to produce constraints.
  std::map<std::string, goalt> goal_map;

  /// Whether the assumption of a satisfiable goal of
  /// solve_goals_individually is still pushed.
  bool isolated_goal_pushed = false;
};

#endif // CPROVER_GOTO_CHECKER_GOTO_SYMEX_PROPERTY_DECIDER_H
