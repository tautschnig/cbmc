/*******************************************************************\

Module: Cost summaries of C library functions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Cost summaries of C library functions whose model in
/// src/ansi-c/library has a cost (number of executed GOTO instructions)
/// that differs from the cost of real implementations, or which have no
/// model at all.

#ifndef CPROVER_GOTO_INSTRUMENT_COST_LIBRARY_SUMMARIES_H
#define CPROVER_GOTO_INSTRUMENT_COST_LIBRARY_SUMMARIES_H

#include <util/irep.h>

#include <cstddef>
#include <vector>

/// The shape of the cost of a library function, as a function of (some of)
/// its arguments. In the following, `a0` and `a1` denote the arguments
/// selected by library_cost_summaryt::arguments.
enum class library_cost_shapet
{
  /// `a0` steps, e.g. the number of bytes copied by memcpy.
  LINEAR,
  /// `a0 * bit_width(a0)` steps, where `bit_width(x)` is the number of bits
  /// needed to represent `x`, i.e., `floor(log2(x)) + 1` for `x > 0`. This is
  /// an estimate of the number of comparisons of a comparison sort.
  N_LOG_N,
  /// `bit_width(a0)` steps, e.g. the comparisons of a binary search.
  LOGARITHMIC,
  /// `min(object_size(a0), a1)` steps if pointer `a0` is not NULL, else zero:
  /// the bytes copied by realloc.
  REALLOC_COPY,
  /// The sum over all selected arguments of `strlen(ai) + 1`. The length is
  /// computed by a loop that is limited to the bounds of the object that the
  /// argument points to.
  STRING_LENGTHS
};

/// A cost summary that is added to the "steps" counter at each call site of
/// a library function.
struct library_cost_summaryt
{
  library_cost_shapet shape;
  /// Indices of the call arguments that the cost depends on.
  std::vector<std::size_t> arguments;
  /// If true, the steps that would be counted in the body of the model (if
  /// there is one) are not counted: the summary replaces the cost of the
  /// body. If false, the summary is added to whatever the body costs.
  bool replaces_body_cost;
};

/// Look up the cost summary of library function \p function_id.
/// \param function_id: name of the called function
/// \return the summary, or nullptr if there is none
const library_cost_summaryt *
find_library_cost_summary(const irep_idt &function_id);

#endif // CPROVER_GOTO_INSTRUMENT_COST_LIBRARY_SUMMARIES_H
