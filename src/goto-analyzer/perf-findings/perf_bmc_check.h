/*******************************************************************\

Module: Performance findings: bounded checks of side conditions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: bounded checks of side conditions using symbolic
/// execution and a SAT solver.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_BMC_CHECK_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_BMC_CHECK_H

#include <goto-programs/goto_program.h>

#include <string>

class goto_modelt;
class message_handlert;

/// The outcome of a bounded check.
enum class perf_bmc_resultt
{
  /// The property holds within the bounds.
  HOLDS,
  /// A counterexample was found.
  FAILS,
  /// The check could not be set up or did not finish.
  INCONCLUSIVE
};

/// A request to check that a call returns the same value in two consecutive
/// iterations of a loop.
struct perf_same_result_queryt
{
  /// The function containing the loop.
  irep_idt function;
  /// The header of the loop.
  goto_programt::const_targett header;
  /// The instructions of the loop, as computed by natural_loopst.
  std::vector<goto_programt::const_targett> body;
  /// The call (a FUNCTION_CALL instruction with a left-hand side).
  goto_programt::const_targett call;
  /// The pointer symbol that the call traverses. In the check it points to
  /// a fresh zero-terminated array with non-deterministic contents.
  symbol_exprt pointer;
  /// The number of elements of that array (including the terminator).
  std::size_t object_size;
  /// The loop unwinding bound used for all loops.
  std::size_t unwind;
};

/// Check whether the call in \p query returns the same value in any two
/// consecutive iterations of the loop. The check starts in an arbitrary
/// state at the loop header (the code before the loop is skipped, so all
/// variables are non-deterministic) except that the traversed pointer points
/// to a fresh zero-terminated object of the given size. Functions without a
/// body are taken to return a non-deterministic value without side effects,
/// so the caller must only ask for loops whose calls are known to be free of
/// side effects on the traversed object.
/// \param goto_model: the model containing the function
/// \param query: the loop, call and traversed object
/// \param message_handler: for debug output
/// \param [out] detail: a short description of the outcome
/// \return the outcome
perf_bmc_resultt perf_check_same_result(
  const goto_modelt &goto_model,
  const perf_same_result_queryt &query,
  message_handlert &message_handler,
  std::string &detail);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_BMC_CHECK_H
