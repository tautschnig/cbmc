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

#include <list>
#include <vector>

class namespacet;
class symbol_exprt;

/// Derives candidates for the number of iterations of an accelerated path
/// after which a loop exits at its exit test.
///
/// The accelerator assigns a nondeterministic value to its loop counter and
/// then the closed forms of the variables after that many iterations. The
/// loop's continuation condition, the negation of the exit condition of the
/// exit test that begins at \p exit_test, is a conjunction (possibly of one
/// conjunct). Each conjunct that compares two expressions whose values after
/// `loop_counter` iterations are linear in `loop_counter` with a constant
/// coefficient, such as `j < m` for `j = j0 + loop_counter`, gives the
/// smallest number of iterations after which that conjunct is false, e.g.
/// `m - j0`. For `j >= 0 && a[j] > x`, the result is j0 + 1 for the first
/// conjunct; the second one reads an array and gives no candidate. A
/// candidate is an expression over the program state at the assignment to
/// the loop counter, and is correct for all states in which the first
/// iteration of the accelerated path is feasible; the loop exits after that
/// many iterations if the other conjuncts hold until then, which the
/// accelerator's guard requires.
/// \param accelerator: the instructions of an accelerator built by
///   \ref polynomial_acceleratort
/// \param exit_test: the first instruction of the loop header, which is where
///   control continues after the accelerator
/// \param loop: the loop that \p accelerator accelerates
/// \param ns: namespace
/// \param [out] loop_counter: the accelerator's loop counter
/// \param [out] data_dependent: set if the exit test was found and a conjunct
///   gives no candidate, i.e. the loop may exit after a number of iterations
///   that depends on data such as array contents
/// \return the trip counts, empty if none could be derived
std::vector<exprt> accelerated_trip_counts(
  const goto_programt &accelerator,
  goto_programt::targett exit_test,
  const natural_loops_mutablet::natural_loopt &loop,
  const namespacet &ns,
  symbol_exprt &loop_counter,
  bool &data_dependent);

/// Builds a summary of an inner loop from one of its accelerators: a copy of
/// \p accelerator in which the nondeterministic choice of the loop counter is
/// replaced by \p trip_count. Each execution of the summary is an execution
/// of \p accelerator, so the summary is sound wherever the accelerator is,
/// whatever \p trip_count is.
/// \param accelerator: the instructions of an accelerator built by
///   \ref polynomial_acceleratort
/// \param trip_count: the number of iterations
/// \param [out] summary: the summary
void build_summary(
  const goto_programt &accelerator,
  const exprt &trip_count,
  goto_programt &summary);

/// Builds the summaries of an inner loop for the trip counts that
/// \ref accelerated_trip_counts finds, see \ref build_summary.
/// \param accelerator: the instructions of an accelerator built by
///   \ref polynomial_acceleratort
/// \param exit_test: see \ref accelerated_trip_counts
/// \param loop: the loop that \p accelerator accelerates
/// \param ns: namespace
/// \param [out] summaries: receives the summaries
/// \param [out] data_dependent: see \ref accelerated_trip_counts
/// \return the number of summaries added to \p summaries
std::size_t build_inner_loop_summaries(
  const goto_programt &accelerator,
  goto_programt::targett exit_test,
  const natural_loops_mutablet::natural_loopt &loop,
  const namespacet &ns,
  std::list<goto_programt> &summaries,
  bool &data_dependent);

#endif // CPROVER_GOTO_INSTRUMENT_ACCELERATE_INNER_LOOP_SUMMARY_H
