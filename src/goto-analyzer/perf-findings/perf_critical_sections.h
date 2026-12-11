/*******************************************************************\

Module: Performance findings: critical-section census

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: a census of critical sections (class C1 of
/// doc/perf-analysis/design/locking-inefficiencies.md, spike S-C1).
///
/// For each call of a lock primitive (analyses/lock_primitives.h) or of a
/// function that acquires a lock and returns with it held (a lock wrapper),
/// the region is the set of instructions of the function that a forward
/// traversal from the acquisition reaches without passing a release of the
/// same lock (the lock stack of DSAC, Bai et al., USENIX ATC 2018, within
/// one function). The extent is a may-extent: an instruction is in the
/// region if some path from the acquisition reaches it with the lock held.
/// The failure edge of a call that reports whether it acquired the lock
/// (trylock, and pthread_mutex_lock's error number) is not followed.
///
/// Locks are identified by their argument expression, with typecasts
/// removed and local variables that are assigned once replaced by their
/// value; a release closes a region if its lock expression is the same.
/// Lock wrappers are summarised bottom-up: a function whose region reaches
/// the end of the function with a lock expressed over its parameters and
/// globals acquires that lock; a release that closes no region of the
/// function releases it; calls of the function then acquire or release the
/// lock with the arguments substituted. This is the shape of the summaries
/// of the thread-modular pass on branch tautschnig/go
/// (`thread_modulart::access_locksets`), as may- rather than must-facts.
///
/// Each region is described by: the lock's scope (a global or static lock,
/// shared by all threads; an element of a global array of locks; a lock
/// that a global pointer points to; a lock in an object, per struct type
/// and field; a parameter), the loops in the region and their bounds from
/// the loop bound analysis (bound-analysis/loop_bounds.h), the calls of
/// expensive functions (input/output, system calls, sleeping or blocking
/// calls, allocation, copies of non-constant size, functions that take a
/// lock of the C library), directly or in the functions it calls, the
/// back-edge cost of the region (the cost model of goto-instrument's
/// --cost-instrument), the nesting of further locks, and whether the lock
/// is acquired and released in every iteration of a loop. A score ranks the
/// regions: the weights of the expensive features, scaled by the scope.
///
/// A lock handed to an asynchronous completion (the kernel's bh_submit() of
/// a locked buffer, whose I/O completion unlocks it) stays held: the region
/// continues until a wait for the release (wait_on_buffer()) or ends with
/// the lock held by the I/O ("released by completion", not escaping). A
/// function that hands its caller's lock off on some path and releases it
/// on others (ext4_read_bh_nowait) hands it off. I/O submission, blocking
/// waits, the acquisition of other sleeping locks and calls of functions of
/// the caller's choosing (callbacks through parameters or registered in
/// globals) are work.
///
/// Frequency from clients: with the client packages that call a
/// library's exported functions in a loop (from other models' loop-callee
/// lists, --perf-client-loops), a region of a global lock on a path from
/// such a function adds 2 log2(1 + clients) to its work, so that short
/// regions that every lookup takes (libical's changes_mutex) rank by how
/// many programs run them per item.
///
/// Global locks on per-object paths (C1h): a region of a global lock that
/// closes and that its function takes on every path (apart from error
/// reports and null tests of an argument), on a path within three calls
/// from an exported function named for the end of an object's lifetime
/// (free, unref, destroy, finalize, dispose, release, delete, disconnect),
/// runs for every object that a client frees (GLib's signal lock in
/// g_signal_handlers_destroy for every GObject; CUPS' string pool lock for
/// every string of an IPP message). Sub-pattern C1c-object-path; with
/// client loops, the clients of the lifetime functions add 2 log2(1 +
/// clients) to the work once more, and 2 more if the region does nothing
/// on the null side of a lookup (an emptiness test, perf_cache_tests.h);
/// such regions are findings even without expensive work.
///
/// Frequency hints from the call graph: a function only called from
/// initialisation or finalisation (the kernel's .init and .exit sections,
/// names such as *_init, *Finalize, and main outside its loops) and a
/// region behind a check of a global that it sets (double-checked lazy
/// initialisation) are ranked down; a global lock in a function that a
/// caller calls in a loop, or that is, or is called from, an entry point
/// (address taken, or exported from a library) is a global lock on a
/// per-request path (sub-pattern C1c-global-hot). Regions of locks whose
/// holders must not sleep that call a blocking function are marked
/// sleep-in-atomic (a correctness bug if the path is feasible, not a
/// performance finding).
///
/// Lazy initialisation per object or key (perf_cache_tests.h): a region
/// that tests a pointer, flag or key and fills it only on the miss side is
/// scored by its hit path, with the miss side's work reported separately;
/// the miss sides of such tests in the functions a region calls are not
/// counted; an acquisition that only runs on the miss side of a test before
/// it is once-guarded.
///
/// Regions with expensive work are reported as findings of class C1. No
/// concurrency semantics is used: whether the lock is contended is not
/// decided, and the score is a static ranking, not a measured cost.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_CRITICAL_SECTIONS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_CRITICAL_SECTIONS_H

#include <util/json.h>

#include "perf_findings.h"

#include <cstddef>
#include <vector>

class goto_modelt;
class message_handlert;

/// Options of the critical-section census.
struct perf_critical_section_optionst
{
  /// Classify the loops in regions by the loop bound analysis; without it,
  /// their bounds are unknown.
  bool loop_bounds = true;
  /// Time after which the loop bound analysis skips its optional parts for
  /// a function (loop_bound_optionst::time_budget_seconds).
  double bound_time_budget = 2;
  /// Once the loop bound analysis has taken this long in total, the bounds
  /// of further loops are unknown.
  double bound_total_budget = 300;
  /// The loops of functions with more instructions get no bound.
  std::size_t bound_max_instructions = 5000;
  /// Functions with more instructions are not searched for regions.
  std::size_t max_function_instructions = 20000;
  /// Rounds of the computation of lock wrapper summaries (wrappers of
  /// wrappers need one round each).
  std::size_t wrapper_rounds = 4;
  /// Functions with more instructions are not lock wrappers.
  std::size_t max_wrapper_instructions = 200;
  /// Functions with more instructions are not wrappers of a wrapper.
  std::size_t max_indirect_wrapper_instructions = 40;
  /// The functions that a region may call are searched to this call depth
  /// and up to this number of functions.
  std::size_t max_call_depth = 6;
  std::size_t max_callees = 2000;
  /// Work found deeper in the calls than this does not make a region a
  /// finding (it still adds to the score, with a decay per call level).
  std::size_t max_finding_depth = 2;
  /// If not empty, write the functions without a body that the model calls
  /// in a loop (directly, or from a function that is called in a loop
  /// within two calls), all functions without a body that it calls, the
  /// thread-starting functions it calls, and the functions it exports to
  /// this file (`-`: standard output): lines
  /// `loop<TAB>callee<TAB>direct<TAB>indirect`, `call<TAB>callee<TAB>sites`,
  /// `threads<TAB>function` and `export<TAB>function`.
  std::string loop_callees_file;
  /// If not empty, read the client packages that call a function in a loop
  /// from this file (lines `function<TAB>count<TAB>package,package,...`):
  /// regions of global locks on paths from such functions (within three
  /// calls) rank by the number of clients (sub-pattern C1c-client-loop).
  std::string client_loops_file;
};

/// Run the census on \p goto_model (as read, before the library is
/// linked), add a C1 finding for each region with expensive work to
/// \p findings, ordered by descending score, and return the census: an
/// object with the array `regions` (all regions) and the object
/// `statistics`.
jsont perf_critical_sections(
  const goto_modelt &goto_model,
  const perf_critical_section_optionst &options,
  message_handlert &message_handler,
  std::vector<perf_findingt> &findings);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_CRITICAL_SECTIONS_H
