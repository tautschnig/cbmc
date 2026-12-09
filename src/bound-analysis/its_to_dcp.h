/*******************************************************************\

Module: Abstraction of integer transition systems into DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Abstraction of an integer transition system (itst, as produced by
/// goto_to_its) into a difference constraint program (dcpt), following
/// Sinn, "Automated Complexity Analysis for Imperative Programs", PhD
/// thesis, TU Wien, 2016 ([T]), Sect. 2.2 (pp. 30-33) and Sect. 4.1
/// (loopus-spec Sect. 2.3-2.7):
///
/// 1. Normalisation. On the transitions leaving the entry location every
///    input variable x (a parameter or a variable with static lifetime that
///    has an entry-value ghost x#entry) is replaced by x#entry, the value at
///    entry. An input that no transition updates is replaced by x#entry
///    everywhere: it keeps its entry value (loopus-spec Q23; in LLVM SSA,
///    which [T] works on, parameters are immutable). Auxiliary temporaries
///    that the guard fixes to a constant are replaced by it.
/// 2. Norms ([T] p. 31, step 1). For each guard constraint `a >= b` of a
///    transition inside a strongly connected component (SCC) of the ITS that
///    mentions a variable modified inside that SCC, the norm a + 1 - b (for
///    `a > b`, which the ITS normalises to `a >= b + 1`, this is a - b).
///    `a = b` yields both a + 1 - b and b + 1 - a. A condition `a != b` was
///    already split into `a > b` and `a < b` by the ITS translation, so both
///    directions get a norm; this is the sound counterpart of the optimistic
///    "`a != 0` is `a > 0` or `a < 0`" of [T] p. 112 (our resolution of
///    loopus-spec Q13). Constraints that only restate the range of a
///    variable's type (`x >= 0` for unsigned x) yield no norm, and neither
///    does a constraint whose norm only grows, stays or is reset to
///    constants on the transitions of the SCC (such a norm is no local
///    bound; this drops most loop exit conditions). Norms from equalities
///    come after all others, so that the greedy choice of local bounds
///    prefers the others. A norm is a symbolic constant if it mentions entry
///    values only, and a variable otherwise.
/// 3. Transition abstraction ([T] p. 31, step 2). For each variable norm e1
///    and each transition τ into a location at which all variables of e1
///    are live, the post-value e1' is computed by substitution. If e1' -
///    e2 is an integer c for a norm e2 (e1 itself preferred), the
///    constraint is `e1' <= e2 + c`; this is the check "modulo associativity
///    and commutativity" of [T], since polynomials are kept in a normal
///    form. If e1' - e2 is a non-constant expression d over entry values,
///    the constraint is `e1' <= e2 + [d]` with the symbolic increment [d]
///    ([T] Sect. 4.1.4). If e1' is constant, the constraint resets e1 to the
///    constant. A reset to another expression that the guard bounds from
///    above by a literal k (as in `len = bytes < 256 ? bytes : 256`)
///    becomes the reset `e1' <= k`. Otherwise e1' minus its integer part
///    becomes a new norm
///    (step 2.b of [T]), up to a chain length of max_depth. If e1' contains
///    a temporary (a value the ITS does not know), the solver is asked
///    whether `[e1]' <= [e1] - 1` or `[e1]' <= [e1]` is invariant on τ
///    (Def. 7 of [T], checked semantically; this handles, e.g., division by
///    a constant, which the ITS encodes with auxiliary temporaries). The
///    SAT back end is only used if every temporary of e1' is such an
///    auxiliary or occurs in the guard; a value read from memory that the
///    guard does not constrain can only be bounded by its type, which the
///    interval check covers.
/// 4. Shifted norms ([T] Sect. 4.1.1, p. 84): a decrement `e' <= e - k` with
///    k >= 2 on a transition inside an SCC adds the norm e + (k - 1), which
///    is abstracted like any other norm (this yields rules (i)-(iii) of
///    [T] p. 84 for every k).
/// 5. Guard propagation ([T] p. 32): a variable norm e is a fact at a
///    location l if e >= 1 holds after every transition entering l, given
///    its guard and the facts at its source (a greatest fixpoint, decided by
///    the solver). With large-block encoding this is needed whenever a
///    counter is decremented after an inner loop (loopus-spec Q22).
/// 6. Decrements instead of resets (our extension): on a transition τ
///    inside an SCC, a reset `e1' <= k` to a literal becomes
///    `[e1]' <= [e2] - 1` if e1 depends on the variable norm e2 on another
///    transition with the same source and target (modulo the
///    location_classes of its_to_dcp) and e2 >= k + 1 holds on τ. Example:
///    `len = min(bytes, 256); ...; bytes -= len;`. With e2 = e1 this is the
///    flag abstraction of [T] Sect. 4.1.2.
/// 7. Abstraction II ([T] Sect. 2.2.2): `e1' <= e2 + c` becomes
///    `[e1]' <= [e2] + c` if c >= 0. If c < 0, the solver checks whether
///    e2 >= -c holds whenever τ is taken (then the constraint keeps c), or
///    e2 > 0 (then it becomes `[e1]' <= [e2] - 1`, [T]'s guard case);
///    otherwise it becomes `[e1]' <= [e2]`. Guards are thus inferred only
///    where Abstraction II needs them ([T] step 3 infers all of them; the
///    others are never used). A reset to a constant expression d over
///    entry values becomes `[e1]' <= [d - k] + k` with k the non-negative
///    integer part of d (or `[e1]' <= [d]` exactly, if that part is
///    negative).
/// 8. Clean-up for well-definedness ([T] p. 32): constraints whose
///    right-hand side is not defined at the source location are removed
///    until use(l) ⊆ def(l) holds at every location.
///
/// Solver queries assume the guard of the transition and the side
/// conditions the ITS records for it; those of steps 6 and 7 also assume
/// the facts of step 5 at its source.
///
/// Soundness: every concrete transition (on which the side conditions of
/// the ITS hold) satisfies all constraints of its DCP transition, and every
/// atom is a clamped norm max(e, 0), so every run of the program on which
/// the side conditions hold maps to a run of the DCP with the same
/// transitions ([T] Defs. 7-8).

#ifndef CPROVER_BOUND_ANALYSIS_ITS_TO_DCP_H
#define CPROVER_BOUND_ANALYSIS_ITS_TO_DCP_H

#include "dcp.h"
#include "its.h"
#include "its_solver.h"

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <vector>

class message_handlert;

/// Options of its_to_dcp.
struct its_to_dcp_optionst
{
  /// Maximum length of a chain of norms created by step 2.b of [T] p. 31
  /// (the limit [T] p. 32 mentions without a value)
  std::size_t max_depth = 3;
  /// Maximum number of variable norms; further ones are not created
  std::size_t max_norms = 150;
  /// Whether to add shifted norms for decrements by k >= 2
  bool shifted_norms = true;
  /// Whether to check candidate constraints semantically (with the
  /// solver) when a post-value contains a temporary
  bool semantic_constraints = true;
  /// Maximum number of auxiliary temporaries per transition that are
  /// checked for a constant value (step 1)
  std::size_t max_fixed_temporaries = 8;
  /// Whether to create norms from guard constraints that mention only
  /// variables not modified in the SCC (normally such constraints cannot
  /// limit the number of iterations)
  bool all_guard_norms = false;
  /// If set, the solver queries of the abstraction throw an
  /// analysis_exceptiont once this time has passed (its_solvert::deadline)
  std::optional<std::chrono::steady_clock::time_point> deadline;
};

/// A norm of the abstraction: an integer expression over the ITS variables.
struct its_normt
{
  enum class origint
  {
    /// From a guard constraint (step 2)
    GUARD,
    /// Created by step 2.b of [T] p. 31
    DERIVED,
    /// A shifted norm e + (k - 1) (step 4)
    SHIFTED,
    /// A reset value or a symbolic increment (a symbolic constant)
    CONSTANT
  };

  its_polynomialt polynomial;
  /// Whether the norm mentions only entry values (a symbolic constant)
  bool is_constant = false;
  origint origin = origint::GUARD;
  /// Length of the chain of step 2.b that created the norm
  std::size_t depth = 0;
  /// The atom [norm] of the DCP
  dcp_atomt atom = 0;
  /// The human-readable form of [norm]: the expression if it is known to be
  /// non-negative, else `max(expression, 0)`
  std::string display;
};

/// Statistics of an abstraction.
struct its_to_dcp_statisticst
{
  std::size_t norms = 0;
  std::size_t variable_norms = 0;
  std::size_t constraints = 0;
  /// Constraints found by the semantic check
  std::size_t semantic_constraints = 0;
  /// Constraints removed by the clean-up
  std::size_t removed_constraints = 0;
  /// Norms not created because of max_depth or max_norms
  std::size_t norms_not_created = 0;
  its_solver_statisticst solver;
};

/// The result of its_to_dcp.
struct its_to_dcp_resultt
{
  /// The DCP. Its locations have the names and the indices of the ITS
  /// locations, and transition i (named `t<i>`) abstracts ITS transition i.
  dcpt dcp;
  /// The norms, in order of creation
  std::vector<its_normt> norms;
  /// For each atom of the DCP that is a norm, the index into `norms`
  std::map<dcp_atomt, std::size_t> norm_of_atom;
  its_to_dcp_statisticst statistics;

  /// \return the norm behind the symbolic constant or variable named
  ///   \p name, or nullptr
  const its_normt *find_norm(const irep_idt &name) const;
};

/// Abstracts \p its into a DCP, see the file documentation.
/// \param its: an ITS with entry and exit location, as produced by
///   goto_to_its
/// \param options: options of the abstraction
/// \param message_handler: receives debug output
/// \param location_classes: optionally, for each location of \p its the
///   location of the program it stands for (e.g. after contextualization);
///   transitions whose targets stand for the same location count as
///   parallel transitions
/// \return the DCP, which is fan-in free and well-defined
its_to_dcp_resultt its_to_dcp(
  const itst &its,
  const its_to_dcp_optionst &options,
  message_handlert &message_handler,
  const std::vector<its_locationt> &location_classes = {});

#endif // CPROVER_BOUND_ANALYSIS_ITS_TO_DCP_H
