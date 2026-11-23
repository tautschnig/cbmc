/*******************************************************************\

Module: Loop Acceleration

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Summaries of accelerated inner loops for accelerating enclosing loops

#ifndef CPROVER_GOTO_INSTRUMENT_ACCELERATE_INNER_LOOP_SUMMARY_H
#define CPROVER_GOTO_INSTRUMENT_ACCELERATE_INNER_LOOP_SUMMARY_H

#include <goto-programs/goto_program.h>

#include <analyses/natural_loops.h>

#include <optional>

class namespacet;
class symbol_exprt;

/// Derives the number of iterations of an accelerated path after which a loop
/// exits at its exit test.
///
/// The accelerator assigns a nondeterministic value to its loop counter and
/// then the closed forms of the variables after that many iterations. If the
/// loop's exit test, which begins at \p exit_test, compares two expressions
/// whose values after `loop_counter` iterations are linear in `loop_counter`
/// with a constant coefficient, such as `j < m` for `j = j0 + loop_counter`,
/// the result is the smallest number of iterations for which the exit test
/// leaves the loop, e.g. `m - j0`. It is an expression over the program state
/// at the assignment to the loop counter, and is correct for all states in
/// which the first iteration of the accelerated path is feasible.
/// \param accelerator: the instructions of an accelerator built by
///   \ref polynomial_acceleratort
/// \param exit_test: the first instruction of the loop header, which is where
///   control continues after the accelerator
/// \param loop: the loop that \p accelerator accelerates
/// \param ns: namespace
/// \param [out] loop_counter: the accelerator's loop counter
/// \return the trip count, or an empty optional if it could not be derived
std::optional<exprt> accelerated_trip_count(
  const goto_programt &accelerator,
  goto_programt::targett exit_test,
  const natural_loops_mutablet::natural_loopt &loop,
  const namespacet &ns,
  symbol_exprt &loop_counter);

/// Builds a deterministic summary of an inner loop from one of its
/// accelerators: a copy of \p accelerator in which the nondeterministic choice
/// of the loop counter is replaced by \ref accelerated_trip_count. Each
/// execution of the summary is an execution of \p accelerator, so the summary
/// is sound wherever the accelerator is.
/// \param accelerator: the instructions of an accelerator built by
///   \ref polynomial_acceleratort
/// \param exit_test: see \ref accelerated_trip_count
/// \param loop: the loop that \p accelerator accelerates
/// \param ns: namespace
/// \param [out] summary: the summary
/// \return true if the trip count could be derived and \p summary was built
bool build_inner_loop_summary(
  const goto_programt &accelerator,
  goto_programt::targett exit_test,
  const natural_loops_mutablet::natural_loopt &loop,
  const namespacet &ns,
  goto_programt &summary);

#endif // CPROVER_GOTO_INSTRUMENT_ACCELERATE_INNER_LOOP_SUMMARY_H
