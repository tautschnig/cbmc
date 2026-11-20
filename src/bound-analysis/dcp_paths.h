/*******************************************************************\

Module: Paths and strongly connected components of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Path enumeration ([T] Def. 33), reachability and strongly connected
/// components on the control-flow graph of a difference constraint program.
/// [T] refers to Sinn, "Automated Complexity Analysis for Imperative
/// Programs", PhD thesis, TU Wien, 2016.

#ifndef CPROVER_BOUND_ANALYSIS_DCP_PATHS_H
#define CPROVER_BOUND_ANALYSIS_DCP_PATHS_H

#include "dcp.h"

#include <vector>

/// A path, given by its sequence of transitions.
using dcp_patht = std::vector<dcp_transitiont>;

/// The result of a path enumeration.
struct dcp_path_sett
{
  std::vector<dcp_patht> paths;
  /// False if the enumeration stopped at the limit; then `paths` is a
  /// strict subset of the requested set.
  bool complete = true;
};

/// The simple cyclic paths of \p dcp ([T] Def. 33), one per equivalence
/// class of ≈ (equal sets of transitions). Each cycle is reported once,
/// starting at its location with the smallest index.
/// \param dcp: the DCP
/// \param limit: maximum number of paths to enumerate
dcp_path_sett simple_cycles(const dcpt &dcp, std::size_t limit);

/// S(from, to) of [T] Def. 33 for from != to: the paths from \p from to
/// \p to whose prefix without the last location is acyclic.
dcp_path_sett simple_paths(
  const dcpt &dcp,
  dcp_locationt from,
  dcp_locationt to,
  std::size_t limit);

/// S_a(from, to) of [T] Def. 33: the paths from \p from to \p to that visit
/// no location twice; empty if from == to.
dcp_path_sett acyclic_paths(
  const dcpt &dcp,
  dcp_locationt from,
  dcp_locationt to,
  std::size_t limit);

/// SumID(path)(v) of [T] Def. 35: the sum of the increments and decrements
/// of \p v on the transitions of \p path, each transition counted once;
/// resets are ignored. Symbolic increments contribute their symbolic
/// constant.
bound_exprt
sum_of_increments(const dcpt &dcp, const dcp_patht &path, dcp_atomt v);

/// Determines which transitions lie on a cycle (belong to a strongly
/// connected component) of the graph of \p dcp without the transitions
/// marked in \p removed.
/// \param dcp: the DCP
/// \param removed: per transition, whether it is removed from the graph
/// \param add_exit_to_entry: whether to add an edge from the exit to the
///   entry location ([T] Sect. 3.6, p. 63)
/// \return per transition, whether it is not removed and on a cycle
std::vector<bool> transitions_on_cycles(
  const dcpt &dcp,
  const std::vector<bool> &removed,
  bool add_exit_to_entry);

/// Whether there is a path, possibly empty, from \p from to \p to in the
/// graph of \p dcp without the transitions marked in \p removed.
bool is_reachable(
  const dcpt &dcp,
  dcp_locationt from,
  dcp_locationt to,
  const std::vector<bool> &removed);

#endif // CPROVER_BOUND_ANALYSIS_DCP_PATHS_H
