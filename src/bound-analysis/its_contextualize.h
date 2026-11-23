/*******************************************************************\

Module: Contextualization of integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Contextualization, a control-flow refinement of integer transition
/// systems (Sinn, "Automated Complexity Analysis for Imperative Programs",
/// PhD thesis, TU Wien, 2016 ([T]), Sect. 4.1.3, pp. 86-89; Zuleger et al.,
/// SAS 2011, Sect. 6.1): every location on a cycle is split by the
/// transition through which it was entered, and a transition τ2 leaving
/// such a location l gets one copy per transition τ1 entering l for which
/// τ1 followed by τ2 is feasible. Locations on no cycle are not split, as
/// their context does not help to bound loops (our restriction). With
/// large-block encoding one application suffices in practice ([T] p. 89).
/// Transitions whose source becomes unreachable are dropped.
///
/// The refined ITS has the same variables. Its locations other than the
/// entry and exit carry no loop information; the mapping back to the
/// original transitions and locations is returned instead.

#ifndef CPROVER_BOUND_ANALYSIS_ITS_CONTEXTUALIZE_H
#define CPROVER_BOUND_ANALYSIS_ITS_CONTEXTUALIZE_H

#include "its.h"

#include <cstddef>
#include <optional>
#include <vector>

class its_solvert;

/// The result of contextualize.
struct contextualized_itst
{
  itst its;
  /// per transition of `its`: the transition of the original ITS it copies
  std::vector<its_transitiont> transition_origin;
  /// per location of `its`: the location of the original ITS it splits
  std::vector<its_locationt> location_origin;
};

/// Contextualizes \p its, see the file documentation.
/// \param its: an ITS with entry and exit location
/// \param solver: decides feasibility of pairs of transitions; its ITS must
///   have the same variables as \p its
/// \param max_transitions: the largest number of candidate pairs (and thus
///   transitions of the result) to consider
/// \return the refined ITS, or an empty optional if it would have more than
///   \p max_transitions transitions
std::optional<contextualized_itst> contextualize(
  const itst &its,
  its_solvert &solver,
  std::size_t max_transitions);

#endif // CPROVER_BOUND_ANALYSIS_ITS_CONTEXTUALIZE_H
