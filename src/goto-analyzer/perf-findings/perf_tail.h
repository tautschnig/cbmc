/*******************************************************************\

Module: Performance findings: searches from a cursor to the end

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: tail walks, searches of a collection from a
/// position held in a cursor location to its end (Rust's
/// `self.src[self.cursor..].find('"')`, or a call of a function that does
/// one). A loop that repeats such a search while it advances the cursor by
/// less than the search covers (by a constant, or by the result of another,
/// shorter search) searches the same rest of the input again in every
/// iteration: O(n*m) for n iterations over m remaining items (F2, a tail
/// rescan). A loop that advances the cursor to where the search stopped
/// (by the search's result) is a linear scan and is not one.
///
/// Facts of the function's own tail walks (and of its callees', lifted
/// through their arguments) are kept in function_summaryt::tail_walks,
/// unless the function itself advances the cursor by the walk's result.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_TAIL_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_TAIL_H

#include <goto-programs/goto_program.h>

#include "perf_path.h"

#include <set>
#include <vector>

class function_contextt;

/// A tail walk of a call, in terms of the calling function.
struct perf_tail_walkt
{
  /// The collection searched (the object, e.g. `p0->src`).
  perf_patht collection;
  /// The integer location the search starts at (e.g. `p0->cursor.cursor`).
  perf_patht cursor;
  /// The function and line of the search.
  std::string origin;
};

/// \param context: the calling function
/// \param call: a call in it
/// \return the tail walks of the callee's summary, in terms of the calling
///   function (paths rooted at its parameters, globals or locals)
std::vector<perf_tail_walkt> perf_call_tail_walks(
  const function_contextt &context,
  goto_programt::const_targett call);

/// \param context: a function
/// \param call: a call in it with a left-hand side
/// \return the local symbols whose value may be computed from the result of
///   \p call, through assignments and the results of calls that are passed
///   such a value; not through searches (calls with a linear cost: their
///   result is a position in the data, not the walked distance)
std::set<irep_idt> perf_result_dependents(
  const function_contextt &context,
  goto_programt::const_targett call);

/// A change of a cursor location.
struct perf_cursor_movet
{
  goto_programt::const_targett at;
  /// The new value is computed from a value in the dependents given.
  bool by_result = false;
  /// Through a call whose summary increases the cursor.
  bool through_call = false;
};

/// \param context: a function
/// \param instructions: the instructions to look at (e.g. a loop's)
/// \param cursor: a location, in terms of the function
/// \param dependents: symbols (from perf_result_dependents)
/// \param skip: an instruction not to count (the walking call)
/// \return the assignments to \p cursor and the calls that increase it
///   (their callees' summaries list it in grown_fields)
std::vector<perf_cursor_movet> perf_cursor_moves(
  const function_contextt &context,
  const std::vector<goto_programt::const_targett> &instructions,
  const perf_patht &cursor,
  const std::set<irep_idt> &dependents,
  goto_programt::const_targett skip);

/// \param context: a function
/// \param instructions: instructions of the function (e.g. a loop's)
/// \return the tail walks (collection and cursor) of the calls among
///   \p instructions that the instructions advance the cursor of by the
///   walk's result
std::set<std::pair<perf_patht, perf_patht>> perf_consumed_tail_walks(
  const function_contextt &context,
  const std::vector<goto_programt::const_targett> &instructions);

/// \param context: a function
/// \return the tail walks of the calls of the function that its summary
///   keeps: rooted at its parameters or globals, not on paths that only
///   lead to an error result, and not advanced by the result of a walk of
///   the same collection from the same cursor in the function itself
std::map<std::pair<perf_patht, perf_patht>, std::string>
perf_own_tail_walks(const function_contextt &context);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_TAIL_H
