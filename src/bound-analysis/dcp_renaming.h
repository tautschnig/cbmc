/*******************************************************************\

Module: Variable renaming of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Variable renaming via the variable flow graph, which makes the reset
/// graph of a stratifiable DCP acyclic and adds flow sensitivity (Sinn,
/// "Automated Complexity Analysis for Imperative Programs", PhD thesis, TU
/// Wien, 2016 ([T]), Sect. 3.5.3, Def. 32, pp. 59-62).

#ifndef CPROVER_BOUND_ANALYSIS_DCP_RENAMING_H
#define CPROVER_BOUND_ANALYSIS_DCP_RENAMING_H

#include "dcp.h"

/// The result of rename_variables.
struct dcp_renaming_resultt
{
  /// The renamed DCP, or a copy of the input if it is not stratifiable
  dcpt dcp;
  /// Whether the input is stratifiable, i.e., no strongly connected
  /// component of its variable flow graph contains two different variables
  /// at the same location
  bool stratifiable;
};

/// Renames the variables of \p dcp: each strongly connected component of
/// the variable flow graph (nodes V × L, an edge (y, l1) -> (x, l2) for
/// each constraint `x' <= y + c` with x, y variables on a transition from
/// l1 to l2) becomes one fresh variable, and `x' <= a + c` on l1 -> l2
/// becomes `ς(x, l2)' <= ς(a, l1) + c` ([T] Def. 32). Constants are kept.
///
/// Naming (our choice): a component keeps the name of its variable if all
/// its nodes belong to one variable and that variable has no other
/// component; otherwise it is named `v@l` after its first node (v, l) in
/// the order of variables, then locations.
///
/// Non-stratifiable DCPs would first need the location splitting of [T]
/// Figs. 3.11-3.12, for which [T] gives no general algorithm (loopus-spec
/// Q16); this is not implemented, the input is returned unchanged.
dcp_renaming_resultt rename_variables(const dcpt &dcp);

#endif // CPROVER_BOUND_ANALYSIS_DCP_RENAMING_H
