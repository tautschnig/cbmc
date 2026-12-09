/*******************************************************************\

Module: Satisfiability of ITS constraints

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Satisfiability checks for conjunctions of constraints of an integer
/// transition system (itst), as needed by the abstraction of an ITS into a
/// difference constraint program (loopus-spec Sect. 2.5: guard queries and
/// invariance checks of candidate difference constraints).
///
/// Every variable is restricted to its range (itst::range), the range of
/// its C type, which holds in every state of the source program (for
/// values computed by arithmetic on the ITS, under the side conditions the
/// ITS records). Queries are answered in two stages:
/// 1. a syntactic check by interval arithmetic (its_conjunctiont::implies),
///    which needs no solver;
/// 2. bit-blasting with CBMC's SAT-based bit-vector back end (boolbvt).
///    Each variable becomes a signed bit-vector constrained to its range,
///    and the width is chosen such that no polynomial of the query can
///    overflow within the ranges. The check is therefore exact over the
///    integers, including non-linear constraints.
///
/// Constraints of the premise that mention a variable without a finite
/// range, that would need a width above max_width, that are not linear, or
/// that share no variable (directly or through other premise constraints)
/// with the constraints to be checked are dropped from the query; this
/// weakens the premise, so an answer "unsatisfiable" remains correct (and
/// keeps SAT instances small). If the constraints to be checked need a
/// variable without a finite range, the answer is "unknown". Results of SAT
/// calls are cached.

#ifndef CPROVER_BOUND_ANALYSIS_ITS_SOLVER_H
#define CPROVER_BOUND_ANALYSIS_ITS_SOLVER_H

#include "its.h"

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

class message_handlert;

/// Statistics of an its_solvert.
struct its_solver_statisticst
{
  /// Number of queries
  std::size_t queries = 0;
  /// Queries answered by the syntactic check
  std::size_t syntactic = 0;
  /// Queries passed to the SAT solver
  std::size_t sat_calls = 0;
  /// Queries answered "unknown"
  std::size_t unknown = 0;
  /// Queries answered from the cache of earlier SAT calls
  std::size_t cached = 0;
  /// Time spent in the SAT back end
  std::chrono::duration<double> sat_time{0};
};

/// Decides satisfiability of conjunctions of ITS constraints within the
/// variable ranges of an ITS. The ITS must outlive this object.
class its_solvert
{
public:
  enum class resultt
  {
    SATISFIABLE,
    UNSATISFIABLE,
    UNKNOWN
  };

  /// \param its: the ITS that provides the variable ranges
  /// \param message_handler: receives debug messages
  its_solvert(const itst &its, message_handlert &message_handler);

  /// Whether \p premise ∧ \p constraints has a model in which every
  /// variable lies in its range.
  /// \param premise: a conjunction, typically the guard of a transition
  /// \param constraints: further constraints, all of which are kept
  resultt check(
    const its_conjunctiont &premise,
    const std::vector<its_constraintt> &constraints);

  /// \return true if \p premise implies \p constraint within the variable
  ///   ranges (\p constraint must not be an equality); false if not, or if
  ///   this could not be decided
  bool
  implies(const its_conjunctiont &premise, const its_constraintt &constraint);

  /// \return the value of \p v if it is the same in every model of
  ///   \p premise within the variable ranges (and there is a model); an
  ///   empty optional otherwise, or if this could not be decided
  std::optional<mp_integer>
  fixed_value(const its_conjunctiont &premise, its_vart v);

  const its_solver_statisticst &statistics() const
  {
    return stats;
  }

  /// Largest bit-vector width used in a query
  std::size_t max_width = 256;

  /// If set, check(), implies() and fixed_value() throw an
  /// analysis_exceptiont once this time has passed (the time limit of the
  /// loop bound analysis of one function, loop_bound_optionst::max_seconds)
  std::optional<std::chrono::steady_clock::time_point> deadline;

  /// Time limit per SAT call in seconds (0 for no limit), where supported
  /// by the SAT solver
  unsigned time_limit_seconds = 2;

private:
  const itst &its;
  message_handlert &message_handler;
  its_solver_statisticst stats;
  std::map<std::string, resultt> cache;

  /// \return the number of bits of a signed bit-vector that can hold every
  ///   value of \p p, and of \p bound, for variables in their ranges; or an
  ///   empty optional if a variable of \p p has no finite range
  std::optional<std::size_t>
  width_of(const its_polynomialt &p, const mp_integer &bound) const;

  /// \param [out] model: if not null and the result is SATISFIABLE, the
  ///   value of each variable of the query
  resultt bit_blast(
    const its_conjunctiont &premise,
    const std::vector<its_constraintt> &constraints,
    std::map<its_vart, mp_integer> *model = nullptr);
};

#endif // CPROVER_BOUND_ANALYSIS_ITS_SOLVER_H
