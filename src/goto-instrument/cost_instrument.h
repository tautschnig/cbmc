/*******************************************************************\

Module: Cost instrumentation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Cost instrumentation: ghost counters that track the resources (steps,
/// heap bytes) consumed by an execution.
///
/// The instrumentation adds the following global variables of type
/// `unsigned long long` (64 bits), all initialised to zero:
///
/// - `__CPROVER_cost_steps`: incremented by one at each taken loop back-edge
///   and at each function entry (configurable), and by the cost summary of
///   library functions at their call sites (see cost_library_summaries.h);
///   allocations requesting zero-initialised memory (calloc) add their size.
/// - `__CPROVER_cost_allocated_bytes`: total number of bytes requested by
///   `__CPROVER_allocate`, which all heap allocation models (malloc, calloc,
///   realloc, operator new, ...) use.
/// - `__CPROVER_cost_live_bytes`: allocated bytes minus bytes released via
///   `__CPROVER_deallocate` (called by the free and delete models).
/// - `__CPROVER_cost_peak_live_bytes`: the maximum of the live bytes.
/// - `__CPROVER_cost_unknown_calls`: number of calls to functions that have
///   no body and no cost summary. A non-zero value means that the cost of the
///   execution is unknown.
/// - With per-loop counters enabled, `__CPROVER_cost_loop_F_N` counts the
///   taken back-edges of loop N of function F (loop numbers as shown by
///   `--show-loops`).
///
/// All updates saturate at the maximum value instead of wrapping around, and
/// all inserted instructions carry pragmas that disable the automatic checks,
/// so that the instrumentation does not add properties (other than the
/// optional cost bounds) to the program.

#ifndef CPROVER_GOTO_INSTRUMENT_COST_INSTRUMENT_H
#define CPROVER_GOTO_INSTRUMENT_COST_INSTRUMENT_H

#include <util/mp_arith.h>

#include <list>
#include <string>
#include <utility>

class cmdlinet;
class goto_modelt;
class message_handlert;

/// Configuration of the cost instrumentation.
struct cost_instrument_optionst
{
  /// Increment the steps counter at each taken loop back-edge.
  bool steps_at_back_edges = true;
  /// Increment the steps counter at each function entry.
  bool steps_at_function_entries = true;
  /// Add one counter per loop.
  bool per_loop_counters = false;
  /// Pairs of counter name and bound: after each update of the named counter
  /// assert that its value does not exceed the bound. A counter may be given
  /// several bounds; each gives its own assertion, so that a single run of
  /// cbmc decides all of them. Counter names are
  /// `steps`, `allocated-bytes`, `live-bytes`, `peak-live-bytes`,
  /// `unknown-calls`, or `loop:F.N` (requires per-loop counters).
  std::list<std::pair<std::string, mp_integer>> bounds;
};

/// Build the cost instrumentation options from the command line.
/// \param cmdline: the command line, see OPT_COST_INSTRUMENT
/// \return the options
/// \throws invalid_command_line_argument_exceptiont for malformed values
cost_instrument_optionst
cost_instrument_options_from_cmdline(const cmdlinet &cmdline);

/// Add ghost cost counters to all functions of \p goto_model. Library models
/// (see `--add-library`) should have been added before, as allocations and
/// deallocations are tracked in their bodies, and calls to functions without
/// a body are counted as calls of unknown cost. Function pointers should have
/// been removed.
/// \param goto_model: the model to instrument
/// \param options: configuration
/// \param message_handler: for status and warning messages
void cost_instrument(
  goto_modelt &goto_model,
  const cost_instrument_optionst &options,
  message_handlert &message_handler);

// clang-format off
#define OPT_COST_INSTRUMENT \
  "(cost-instrument)(cost-steps):(cost-loop-counters)(cost-assert):"

#define HELP_COST_INSTRUMENT \
  " {y--cost-instrument} \t add ghost counters for steps," \
  " allocated, live and peak live heap bytes, and calls of unknown cost" \
  " (adds the library models first)\n" \
  " {y--cost-steps} {up} \t increment the steps counter at the comma-" \
  "separated program points {up}, a subset of {yback-edges}," \
  " {yfunction-entries} (default: both), or {ynone}\n" \
  " {y--cost-loop-counters} \t add a counter of taken back-edges for each" \
  " loop\n" \
  " {y--cost-assert} {uc}:{un} \t assert that counter {uc} never exceeds" \
  " {un} (may be repeated, also for the same counter: one assertion per" \
  " bound); {uc} is one of {ysteps}, {yallocated-bytes}," \
  " {ylive-bytes}, {ypeak-live-bytes}, {yunknown-calls}, {yloop:}{uf}.{ui}\n"
// clang-format on

#endif // CPROVER_GOTO_INSTRUMENT_COST_INSTRUMENT_H
