/*******************************************************************\

Module: Reset graphs and reset chains of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The reset (chain) graph of a difference constraint program and its reset
/// chains, following Sinn, "Automated Complexity Analysis for Imperative
/// Programs", PhD thesis, TU Wien, 2016 ([T]): Def. 28 (p. 52), Def. 30
/// (p. 58) and Def. 41 (p. 77).

#ifndef CPROVER_BOUND_ANALYSIS_RESET_GRAPH_H
#define CPROVER_BOUND_ANALYSIS_RESET_GRAPH_H

#include "dcp.h"

#include <limits>
#include <set>
#include <vector>

/// An edge (from, transition, offset, to) of the reset graph: the reset
/// `to' <= from + offset` on `transition` ([T] Def. 28).
struct reset_edget
{
  dcp_atomt from;
  dcp_transitiont transition;
  mp_integer offset;
  std::optional<dcp_atomt> symbolic_offset;
  dcp_atomt to;
};

/// The reset graph of a DCP: nodes are atoms, edges are resets.
class reset_grapht
{
public:
  explicit reset_grapht(const dcpt &dcp);

  /// \return the edges ending in \p atom
  const std::vector<reset_edget> &edges_into(dcp_atomt atom) const
  {
    return incoming.at(atom);
  }

  /// Whether the reset graph is acyclic (a reset DAG).
  bool is_dag() const
  {
    return acyclic;
  }

  /// Whether the sub-graph over the variables is a forest (a reset forest),
  /// i.e., it has no cycle when edge directions are ignored.
  bool is_forest() const;

  /// The number of paths from \p from to \p to (1 if they are equal),
  /// saturated at 2, which suffices for atm1 and atm2 ([T] Def. 30).
  /// Requires a reset DAG.
  std::size_t number_of_paths(dcp_atomt from, dcp_atomt to) const;

private:
  std::vector<std::vector<reset_edget>> incoming;
  std::vector<std::vector<reset_edget>> outgoing;
  std::vector<bool> is_variable;
  bool acyclic = true;
};

/// A reset chain κ = a_n -(τ_n, c_n)-> a_{n-1} ... -(τ_1, c_1)-> a_0 with
/// n > 0 ([T] Def. 28). `edges[0]` is the edge leaving a_n = in(κ),
/// `edges.back()` the edge ending in a_0.
struct reset_chaint
{
  std::vector<reset_edget> edges;

  /// in(κ) = a_n
  dcp_atomt in() const
  {
    return edges.front().from;
  }

  /// The variable a_0 the chain ends in.
  dcp_atomt end() const
  {
    return edges.back().to;
  }

  /// c(κ), the sum of the offsets, as a bound expression
  bound_exprt offset(const dcpt &dcp) const;

  /// trn(κ) = {τ_n, ..., τ_1}
  std::set<dcp_transitiont> transitions() const;

  /// atm(κ) = {a_{n-1}, ..., a_0}; excludes in(κ) as in [T] and JAR'17
  /// (FMCAD'15 Def. 10 includes it).
  std::set<dcp_atomt> atoms() const;

  /// sl(κ), the source location of τ_n ([T] Def. 41)
  dcp_locationt source_location(const dcpt &dcp) const
  {
    return dcp.transition(edges.front().transition).source;
  }
};

/// Whether extending the sound chain \p chain at its start by any edge into
/// in(\p chain) yields a sound chain ([T] Def. 28): in(κ) = a_n must be reset
/// on all paths from the target location of τ_1 to the source location of
/// τ_n. The check is that the source location of τ_n is not reachable from
/// the target location of τ_1 once all transitions resetting a_n are
/// removed. The empty path counts when both locations coincide, so the
/// extension is then unsound (our reading of loopus-spec Q7, the
/// conservative one; [T] does not say).
bool is_soundly_extensible(
  const dcpt &dcp,
  const dcp_updatest &updates,
  const reset_chaint &chain);

/// R̄(v) of [T] Def. 28: the optimal reset chains ending in \p v, i.e., the
/// sound chains that have no sound extension. Requires a reset DAG.
/// \param dcp: the DCP
/// \param updates: its resets and increments
/// \param graph: its reset graph
/// \param v: a variable
/// \param limit: the largest number of chains to construct; a reset DAG can
///   have exponentially many ([T] p. 59)
/// \param [out] complete: if not null, set to false if \p limit was
///   reached, in which case the result is incomplete
std::vector<reset_chaint> optimal_reset_chains(
  const dcpt &dcp,
  const dcp_updatest &updates,
  const reset_grapht &graph,
  dcp_atomt v,
  std::size_t limit = std::numeric_limits<std::size_t>::max(),
  bool *complete = nullptr);

#endif // CPROVER_BOUND_ANALYSIS_RESET_GRAPH_H
