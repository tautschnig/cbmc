/*******************************************************************\

Module: Solver

Author: Daniel Kroening, dkr@amazon.com

\*******************************************************************/

/// \file
/// Solver

#ifndef CPROVER_CPROVER_SOLVER_TYPES_H
#define CPROVER_CPROVER_SOLVER_TYPES_H

#include <util/mathematical_expr.h>
#include <util/std_expr.h>

#include <chrono>
#include <unordered_map>
#include <unordered_set>

class frame_reft
{
public:
  frame_reft() : index(0)
  {
  }
  explicit frame_reft(std::size_t __index) : index(__index)
  {
  }
  std::size_t index;
  friend bool operator==(const frame_reft &a, const frame_reft &b)
  {
    return a.index == b.index;
  }
};

using frame_mapt = std::unordered_map<symbol_exprt, frame_reft, irep_hash>;

class framet
{
public:
  framet(
    symbol_exprt __symbol,
    source_locationt __source_location,
    frame_reft __ref)
    : symbol(std::move(__symbol)),
      source_location(std::move(__source_location)),
      ref(std::move(__ref))
  {
  }

  symbol_exprt symbol;

  // our current hypothesis invariant
  std::vector<exprt> invariants;
  std::unordered_set<exprt, irep_hash> invariants_set;

  /// For each element of \ref invariants, the \ref workt::nondet_base its
  /// propagation starts from: no number larger than this occurs in the
  /// renamed nondeterminism symbols of the invariant.
  std::vector<std::size_t> invariant_nondet_bases;

  // inferred obligations
  std::vector<exprt> obligations;
  std::unordered_set<exprt, irep_hash> obligations_set;

  // auxiliary facts
  std::vector<exprt> auxiliaries;
  std::unordered_set<exprt, irep_hash> auxiliaries_set;

  // formulas where this frame is on the rhs of ⇒
  struct implicationt
  {
    implicationt(
      exprt __lhs,
      function_application_exprt __rhs,
      std::vector<symbol_exprt> __nondet_symbols)
      : lhs(std::move(__lhs)),
        rhs(std::move(__rhs)),
        nondet_symbols(std::move(__nondet_symbols))
    {
    }
    exprt lhs;
    function_application_exprt rhs;

    /// The variables the constraint quantifies over, apart from the state:
    /// one per nondeterministic choice the corresponding instruction makes.
    /// These are bound variables, so each use of the constraint needs its own
    /// copy of them.
    std::vector<symbol_exprt> nondet_symbols;

    /// This constraint with its nondeterminism symbols renamed apart for the
    /// given use of the constraint.  Two uses with distinct \p traversal
    /// numbers get distinct symbols, and hence independent choices.
    /// \param traversal: a number that identifies the use of this constraint
    /// \return the constraint with \ref nondet_symbols renamed, in its
    ///   formulas and in its \ref nondet_symbols alike
    implicationt renamed(std::size_t traversal) const;

    implies_exprt as_expr() const
    {
      return implies_exprt(lhs, rhs);
    }
  };

  std::vector<implicationt> implications;

  // tracking source code origin
  source_locationt source_location = source_locationt::nil();

  void add_auxiliary(exprt);

  /// Add a candidate invariant.
  /// \param invariant: the invariant, which is split into its conjuncts
  /// \param nondet_base: an upper bound for the numbers
  ///   \ref implicationt::renamed used for the nondeterminism symbols that
  ///   occur in \p invariant; 0 if there are none
  void add_invariant(exprt invariant, std::size_t nondet_base);

  void add_obligation(exprt);

  void reset()
  {
    invariants.clear();
    invariants_set.clear();
    invariant_nondet_bases.clear();
    obligations.clear();
    obligations_set.clear();
    auxiliaries.clear();
    auxiliaries_set.clear();
  }

  frame_reft ref;
};

frame_mapt build_frame_map(const std::vector<framet> &frames);

frame_reft find_frame(const frame_mapt &, const symbol_exprt &frame_symbol);

void find_implications(
  const std::vector<exprt> &constraints,
  std::vector<framet> &);

std::vector<framet> setup_frames(const std::vector<exprt> &constraints);

class propertyt
{
public:
  propertyt(
    source_locationt __source_location,
    frame_reft __frame,
    exprt __condition)
    : source_location(std::move(__source_location)),
      frame(std::move(__frame)),
      condition(std::move(__condition))
  {
  }

  irep_idt property_id() const
  {
    return source_location.get_property_id();
  }

  source_locationt source_location;
  frame_reft frame;
  exprt condition;

  using statust = enum { UNKNOWN, PASS, REFUTED, ERROR, DROPPED };
  statust status = UNKNOWN;
  std::chrono::time_point<std::chrono::steady_clock> start, stop;

  // trace information when REFUTED
  struct trace_updatet
  {
    trace_updatet(exprt __address, exprt __value)
      : address(std::move(__address)), value(std::move(__value))
    {
    }
    exprt address, value;
  };

  struct trace_statet
  {
    frame_reft frame;
    std::vector<trace_updatet> updates;
  };

  using tracet = std::vector<trace_statet>;
  tracet trace;
};

std::vector<propertyt> find_properties(
  const std::vector<exprt> &constraints,
  const std::vector<framet> &);

struct workt
{
  using patht = std::vector<frame_reft>;

  workt(
    frame_reft __frame,
    exprt __invariant,
    patht __path,
    std::size_t __nondet_base)
    : frame(std::move(__frame)),
      invariant(std::move(__invariant)),
      path(std::move(__path)),
      nondet_base(__nondet_base)
  {
  }

  // The frame where the invariant is to be established.
  frame_reft frame;
  exprt invariant;

  patht path;

  /// An upper bound for the numbers used in the renamed nondeterminism
  /// symbols in the invariant the derivation of this work item started from.
  /// It is 0 for a property, and larger for a candidate invariant that
  /// generalization built from an obligation, which may contain such symbols.
  std::size_t nondet_base;

  /// The number that propagate() passes to framet::implicationt::renamed when
  /// it propagates the obligation at path[path_index] backwards along
  /// the implications into that frame.  The numbers increase along the path
  /// and are larger than \ref nondet_base, so every use of a constraint on
  /// one derivation gets nondeterminism symbols that do not already occur in
  /// the obligation.  counterexample() uses the same numbers to recover the
  /// choices.
  /// \param path_index: an index into \ref path
  std::size_t traversal(std::size_t path_index) const
  {
    return nondet_base + path_index + 1;
  }
};

#endif // CPROVER_CPROVER_SOLVER_TYPES_H
