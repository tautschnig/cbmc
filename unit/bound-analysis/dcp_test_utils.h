/*******************************************************************\

Module: Test utilities for the bound analysis

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Test utilities for the bound analysis: parsing with checks, and an
/// explicit-state exploration of DCP runs that computes the exact maximum
/// number of executions of a transition and the exact maximum value of a
/// variable for given values of the symbolic constants.
///
/// The exploration relies on monotonicity of DCP semantics: every
/// constraint is an upper bound and a transition is enabled iff every
/// right-hand side is non-negative, so a larger state can simulate a
/// smaller one along the same transitions. Hence it suffices to explore
/// the runs that always choose the largest admitted value. Unconstrained
/// variables are set to 0; in a well-defined DCP they are not read before
/// being constrained again.

#ifndef CPROVER_BOUND_ANALYSIS_DCP_TEST_UTILS_H
#define CPROVER_BOUND_ANALYSIS_DCP_TEST_UTILS_H

#include <bound-analysis/bound_expr.h>
#include <bound-analysis/dcp.h>

#include <map>
#include <optional>
#include <string>

/// Parses \p text, requiring success and a well-formed DCP.
dcpt parse_test_dcp(const std::string &text);

/// \return the transition named \p name, which must exist
dcp_transitiont transition(const dcpt &dcp, const std::string &name);

/// \return the atom named \p name, which must exist
dcp_atomt atom(const dcpt &dcp, const std::string &name);

/// \return the location named \p name, which must exist
dcp_locationt location(const dcpt &dcp, const std::string &name);

/// Valuation of the symbolic constants.
using valuationt = std::map<irep_idt, mp_integer>;

/// Result of an explicit-state exploration.
struct explorationt
{
  /// Whether the state graph has a cycle (some run does not terminate)
  bool cyclic = false;
  /// Maximum over all runs
  mp_integer any_run = 0;
  /// Maximum over complete runs (reaching the exit), if there is one
  std::optional<mp_integer> complete_run;
};

/// The maximum number of executions of \p t on runs from the initial
/// state given by \p valuation.
explorationt
max_executions(const dcpt &dcp, dcp_transitiont t, const valuationt &valuation);

/// The maximum value of \p v at locations where it is defined, on runs
/// from the initial state given by \p valuation.
explorationt
max_value(const dcpt &dcp, dcp_atomt v, const valuationt &valuation);

/// Checks, for all valuations assigning 0..max_value to each symbolic
/// constant, that \p bound
/// is an upper bound on the number of executions of \p t on complete runs
/// (if \p complete_runs_only) or on all runs.
void check_transition_bound(
  const dcpt &dcp,
  dcp_transitiont t,
  const bound_exprt &bound,
  bool complete_runs_only,
  unsigned max_value = 3);

/// As check_transition_bound, for the value of a variable.
void check_variable_bound(
  const dcpt &dcp,
  dcp_atomt v,
  const bound_exprt &bound,
  bool complete_runs_only,
  unsigned max_value = 3);

/// All valuations assigning 0..max_value to each named symbolic constant.
std::vector<valuationt> all_valuations(const dcpt &dcp, unsigned max_value);

#endif // CPROVER_BOUND_ANALYSIS_DCP_TEST_UTILS_H
