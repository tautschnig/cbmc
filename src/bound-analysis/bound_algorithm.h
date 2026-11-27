/*******************************************************************\

Module: Transition and variable bounds of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The bound algorithm for difference constraint programs of Sinn,
/// "Automated Complexity Analysis for Imperative Programs", PhD thesis, TU
/// Wien, 2016 ([T]), Chapter 3, with local bound sets (Sect. 4.2.1) and
/// symbolic increments (Sect. 4.2.4). It computes transition bounds TB(τ)
/// (how often τ can be executed) and variable bounds VB(a) (upper bound
/// invariants), both as expressions over the symbolic constants.
///
/// The variants are selected by two options:
/// - neither: [T] Def. 27 (context-free; includes Defs. 22 and 24 as
///   special cases), with local bound sets [T] Def. 46;
/// - reset chains: [T] Def. 31 (reset DAG; includes Def. 29);
/// - path sensitive: [T] Def. 40 (includes Defs. 36 and 39), with local
///   bound sets [T] Def. 47;
/// - both: [T] Def. 42, the full algorithm. [T] gives no soundness proof
///   for it (loopus-spec Q2).
///
/// Soundness preconditions ([T] Theorems 3, 4, 7): the DCP is fan-in free
/// and well-defined (see dcpt::check_well_formed) and the mapping is a
/// local bound (set) mapping; the path-sensitive variants need a
/// path-sensitive local bound mapping (find_local_bounds with
/// local_bound_optionst::path_sensitive) and bound complete runs only
/// (runs that reach the exit location). "Deterministic" in [T] Thms. 6-7 is
/// read as fan-in free (loopus-spec Q1). The local bounds inferred by
/// [T] Sect. 3.6 are valid for complete runs only, unless
/// local_bound_optionst::complete_runs_only is false.
///
/// Observations not stated in [T] (see the unit tests): reset chains can be
/// less precise than the context-free term, as alternative resets are
/// summed where Def. 27 takes their maximum (twoSCCs: m1 + m2 + 2n instead
/// of max(m1, m2) + 2n); and the path-sensitive Incr counts an increment
/// once per simple cycle through it (xnu: 6 [l] by Def. 42 instead of [l]
/// by Def. 31). All variants are sound under their preconditions, so the
/// minimum of their results is a bound as well.
///
/// Cyclic computations return infinity ([T] p. 42, p. 48). Results are
/// memoised, including results that were cut short by a cycle; those are
/// infinity or contain infinity, hence still upper bounds.

#ifndef CPROVER_BOUND_ANALYSIS_BOUND_ALGORITHM_H
#define CPROVER_BOUND_ANALYSIS_BOUND_ALGORITHM_H

#include "bound_expr.h"
#include "dcp.h"
#include "dcp_paths.h"
#include "local_bounds.h"
#include "reset_graph.h"

#include <iosfwd>
#include <map>
#include <optional>
#include <set>

/// Options of bound_algorithmt.
struct bound_algorithm_optionst
{
  /// Use optimal reset chains ([T] Def. 31). If the reset graph is not
  /// acyclic, the context-free term of [T] Def. 27 is used instead (our
  /// choice; [T] makes the graph acyclic by renaming, see rename_variables).
  bool reset_chains = false;

  /// Path-sensitive increments and location-specific variable bounds ([T]
  /// Def. 40).
  bool path_sensitive = false;

  /// Maximum number of paths to enumerate per path set; if exceeded, the
  /// affected increment or variable bound is infinity.
  std::size_t max_paths = 10000;

  /// Maximum number of optimal reset chains per variable; if exceeded, the
  /// context-free term of [T] Def. 27 is used for that variable.
  std::size_t max_reset_chains = 1000;

  /// Bounds involving integer division ([T] Sect. 4.2.3, Improvement I of
  /// JAR'17): if ζ(τ) = {v} and τ itself carries `v' <= v - k` with
  /// k >= 2, every execution of τ decreases v by at least k, so the total
  /// amount TB(v) by which v can increase (its resets and increments) is
  /// consumed after floor(TB(v) / k) executions of τ.
  bool integer_division = false;

  /// Joint bounds of several transitions (our extension, a form of [T]
  /// Sect. 4.2.2, Improvement II of JAR'17): in sums Σ TB(τ) × w over
  /// increments, resets and the transitions of a loop, transitions are
  /// grouped
  /// - by local bound: if ζ(τ) = {v} and τ decrements v, every execution of
  ///   τ is a decrease of v, so all such τ together execute at most as often
  ///   as v decreases, which is bounded by the right-hand side of TB for v
  ///   (the precondition "τ1 and τ2 cannot be executed without decreasing
  ///   the common local bound twice" of [T] p. 101 holds trivially);
  /// - by source location: the transitions leaving a location that is on
  ///   no cycle (such as the entry) together execute at most once.
  /// A group contributes the minimum of the separate sum and the joint
  /// count times the largest weight. Only for the path-insensitive variants:
  /// the path-sensitive Incr does not bound the number of decreases.
  bool joint_bounds = false;

  static bound_algorithm_optionst definition_27()
  {
    return {};
  }

  static bound_algorithm_optionst definition_31()
  {
    bound_algorithm_optionst options;
    options.reset_chains = true;
    return options;
  }

  static bound_algorithm_optionst definition_40()
  {
    bound_algorithm_optionst options;
    options.path_sensitive = true;
    return options;
  }

  static bound_algorithm_optionst definition_42()
  {
    bound_algorithm_optionst options;
    options.reset_chains = true;
    options.path_sensitive = true;
    return options;
  }
};

/// Computes transition bounds and variable bounds of a DCP. The DCP must
/// outlive this object.
class bound_algorithmt
{
public:
  /// \param dcp: the DCP
  /// \param local_bounds: a local bound (set) mapping, one set per
  ///   transition
  /// \param options: the algorithm variant
  bound_algorithmt(
    const dcpt &dcp,
    local_bound_mappingt local_bounds,
    const bound_algorithm_optionst &options);

  /// TB(τ): a bound on the number of executions of \p transition.
  bound_exprt transition_bound(dcp_transitiont transition);

  /// The sum of the transition bounds of \p transitions, e.g. the back
  /// edges of a loop.
  bound_exprt transition_bound(const std::vector<dcp_transitiont> &transitions);

  /// A bound on the total number of executions of \p transitions, which
  /// must be distinct; with bound_algorithm_optionst::joint_bounds possibly
  /// smaller than the sum of their transition bounds.
  bound_exprt joint_bound(const std::vector<dcp_transitiont> &transitions);

  /// VB(a): a bound on the value of \p atom at every location where it is
  /// defined. In the path-sensitive variant this is the maximum of
  /// VB(a, l) over these locations ([T] Sect. 3.10.1, p. 78).
  bound_exprt variable_bound(dcp_atomt atom);

  /// VB(a, l) of [T] Def. 40 in the path-sensitive variant; VB(a) of
  /// [T] Def. 27 otherwise.
  bound_exprt variable_bound(dcp_atomt atom, dcp_locationt location);

  const local_bound_mappingt &local_bounds() const
  {
    return zeta;
  }

  /// Prints the local bounds and transition bounds of all transitions and
  /// the variable bounds of all variables.
  void output(std::ostream &out);

private:
  const dcpt &dcp;
  const local_bound_mappingt zeta;
  const bound_algorithm_optionst options;
  const dcp_updatest updates;
  const reset_grapht reset_graph;

  /// key of a variable bound; the location is absent in the
  /// path-insensitive variant
  using vb_keyt = std::pair<dcp_atomt, std::optional<dcp_locationt>>;

  std::map<dcp_transitiont, bound_exprt> tb_cache;
  std::map<dcp_atomt, bound_exprt> term_cache;
  std::map<vb_keyt, bound_exprt> vb_cache;
  std::map<dcp_atomt, bound_exprt> incr_cache;
  std::set<dcp_transitiont> tb_active;
  std::set<dcp_atomt> term_active;
  std::set<vb_keyt> vb_active;
  std::set<dcp_atomt> incr_active;

  /// simple cycles and simple entry-exit paths, computed on demand
  std::optional<dcp_path_sett> cyclic_and_entry_exit_paths;
  std::map<std::pair<dcp_locationt, dcp_locationt>, dcp_path_sett>
    acyclic_path_cache;

  /// TB of a single local bound variable: the right-hand side of TB(τ) in
  /// [T] Defs. 27, 31, 40, 42 with ζ(τ) replaced by \p v ([T] Def. 46)
  bound_exprt bound_of_local_bound(dcp_atomt v);
  bound_exprt context_free_reset_term(dcp_atomt v);
  bound_exprt reset_chain_term(dcp_atomt v);
  /// TB of a set of transitions: the minimum ([T] Def. 29)
  bound_exprt minimum_bound(const std::set<dcp_transitiont> &transitions);
  /// A bound on Σ #τ × w over \p terms, for weights w >= 0 and distinct
  /// transitions τ; see bound_algorithm_optionst::joint_bounds
  bound_exprt weighted_bound(
    const std::vector<std::pair<dcp_transitiont, bound_exprt>> &terms);
  /// per location: whether it is on a cycle, computed on demand
  std::optional<std::vector<bool>> location_on_cycle;
  bound_exprt variable_bound_impl(const vb_keyt &key);
  /// Incr(v) of [T] Defs. 27 and 40
  bound_exprt increments(dcp_atomt v);
  const dcp_path_sett &paths_for_increments();
  const dcp_path_sett &acyclic(dcp_locationt from, dcp_locationt to);
};

#endif // CPROVER_BOUND_ANALYSIS_BOUND_ALGORITHM_H
