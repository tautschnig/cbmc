/*******************************************************************\

Module: Performance findings: function summaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: function summaries. For every function with a
/// body, its effects on the caller's memory (pure, input/output, writes
/// through some arguments, unknown) and whether it is a traversal (a
/// read-only loop over an argument), computed as a fixpoint over the call
/// graph from local_may_aliast results. Library functions are described by
/// the tables in perf_library.cpp instead.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SUMMARY_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SUMMARY_H

#include "perf_library.h"

#include <map>
#include <optional>

class goto_functiont;
class goto_functionst;
class namespacet;

/// Functions with more instructions than this are not analysed: the memory
/// needed by local_may_aliast grows with the product of the number of
/// instructions and the number of pointer-valued objects. Their effects are
/// taken to be unknown.
static const std::size_t perf_max_function_instructions = 10000;

/// \param goto_function: a function of the model
/// \return true if \p goto_function is analysed
bool perf_analysed(const goto_functiont &goto_function);

/// Summary of a function with a body.
struct function_summaryt
{
  perf_effectst effects;
  perf_traversalt traversal;
  /// If set, the function returns (the start of) the object its argument
  /// with this index points to, or NULL, or a fresh object, but never a
  /// pointer it advanced (such as the end of the string it appended to).
  std::optional<std::size_t> returns_argument;
};

using summariest = std::map<irep_idt, function_summaryt>;

/// Compute the summaries of all functions with a body.
/// \param goto_functions: the functions of the model
/// \param ns: the namespace of the model
/// \return the summaries, by function name
summariest perf_compute_summaries(
  const goto_functionst &goto_functions,
  const namespacet &ns);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_SUMMARY_H
