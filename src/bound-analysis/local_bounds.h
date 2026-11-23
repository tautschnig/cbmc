/*******************************************************************\

Module: Local bounds of difference constraint programs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Local bound (set) mappings and their inference, following Sinn,
/// "Automated Complexity Analysis for Imperative Programs", PhD thesis, TU
/// Wien, 2016 ([T]): Defs. 16 and 18 (p. 40), Sect. 3.6 (pp. 62-63), local
/// bound sets (Def. 45, Sect. 4.2.1, pp. 95-99) and path-sensitive local
/// bounds (Defs. 37-38, pp. 69-70).

#ifndef CPROVER_BOUND_ANALYSIS_LOCAL_BOUNDS_H
#define CPROVER_BOUND_ANALYSIS_LOCAL_BOUNDS_H

#include "bound_expr.h"
#include "dcp.h"

#include <iosfwd>
#include <vector>

/// An element of a local bound set: a variable of the DCP, or an
/// expression over symbolic constants (such as 1 or infinity) that bounds
/// the transition directly.
struct local_boundt
{
  /// The variable, if this is a variable local bound
  std::optional<dcp_atomt> variable;
  /// The bound, if this is not a variable local bound
  bound_exprt expression;

  static local_boundt of_variable(dcp_atomt v)
  {
    return {v, bound_exprt{}};
  }

  static local_boundt of_expression(bound_exprt e)
  {
    return {std::nullopt, std::move(e)};
  }

  bool is_variable() const
  {
    return variable.has_value();
  }
};

/// ζ(τ) of [T] Def. 45: the number of executions of τ is at most the sum of
/// the number of decreases of the variables in the set plus the values of
/// the expressions in the set. A single local bound ([T] Def. 18) is a
/// singleton set.
using local_bound_sett = std::vector<local_boundt>;

/// A local bound (set) mapping, indexed by transition.
using local_bound_mappingt = std::vector<local_bound_sett>;

/// Options for find_local_bounds.
struct local_bound_optionst
{
  /// The maximum size k of a local bound set ([T] p. 98: "limiting k to 3
  /// is sufficient in practice"); 1 yields single local bounds.
  std::size_t max_set_size = 1;

  /// Whether to infer path-sensitive local bounds ([T] Def. 38), as
  /// required by the path-sensitive bound algorithms ([T] Defs. 36-42).
  bool path_sensitive = false;

  /// Whether the mapping needs to be valid for complete runs only (runs
  /// that reach the exit location). Step 3 below ensures a decrease of a
  /// set member between two executions of τ and, through the extra edge
  /// from exit to entry, after the last execution of τ on a complete run.
  /// On a run that stops early, the last execution of τ may not be followed
  /// by a decrease, so step 3 local bounds can be exceeded by one ([T]
  /// Sect. 3.6 only considers runs ending in the exit location; e.g. Fig.
  /// 4.15 has a run with two executions of τ3 for n = 1, where Def. 27
  /// gives [n]^2). If false, the constant 1 is added to every set found by
  /// step 3, which makes the mapping valid for all runs (our choice).
  bool complete_runs_only = true;

  /// Maximum number of simple paths to enumerate for the path-sensitive
  /// check; if exceeded, no variable is accepted as path-sensitive local
  /// bound (a sound fallback).
  std::size_t max_paths = 10000;

  /// Maximum number of candidates considered for local bound sets of more
  /// than one element (the search is exponential in the set size)
  std::size_t max_set_candidates = 12;

  /// In step 2, choose among the variables that τ decrements one with the
  /// largest decrement, instead of the first (our heuristic: with integer
  /// division, a shifted norm decremented by k yields a bound k times
  /// smaller, [T] Sect. 4.2.3)
  bool prefer_large_decrements = false;
};

/// Infers a local bound mapping by the algorithm of [T] Sect. 3.6,
/// generalised to sets ([T] Sect. 4.2.1):
/// 1. ζ(τ) = {1} if τ is on no cycle of the DCP (the graph without the
///    extra edge from exit to entry; loopus-spec Q17).
/// 2. ζ(τ) = {v} for the first variable v (in declaration order) with τ in
///    ξ(v), the transitions that decrement v; optionally the one with the
///    largest decrement.
/// 3. Otherwise, for k = 1, ..., max_set_size, the first set {v1, ..., vk}
///    of candidates (variables in declaration order, then the constant 1
///    with ξ(1) the transitions on no cycle) such that τ is on no cycle of
///    (L, E ∪ {le -> lb} \ (ξ(v1) ∪ ... ∪ ξ(vk))); for all runs (see
///    complete_runs_only) the edge le -> lb is omitted. Only candidates with
///    a transition of ξ in the strongly connected component of τ are
///    considered, at most max_set_candidates of them if k > 1.
/// 4. Otherwise ζ(τ) = {inf}.
/// The choice among several candidates is greedy, as in loopus ([T]
/// p. 63). With path sensitivity, a candidate set is accepted only if every
/// path of C(τ) (the simple cycles and simple entry-exit paths through τ,
/// [T] Def. 37) decrements some variable of the set ([T] Def. 38 and
/// p. 99); if the set contains the constant 1, the simple entry-exit paths
/// may be left uncovered instead, as every complete run executes exactly
/// one of them. When no set passes, ζ(τ) = {inf}: [T] p. 99 sets ζ(τ) = ∅
/// in this case, which would make the sum of [T] Def. 47 zero; we use the
/// sound reading.
local_bound_mappingt
find_local_bounds(const dcpt &dcp, const local_bound_optionst &options);

/// Prints a local bound set, e.g. "{x, 1}".
std::string
local_bound_set_to_string(const dcpt &dcp, const local_bound_sett &set);

#endif // CPROVER_BOUND_ANALYSIS_LOCAL_BOUNDS_H
