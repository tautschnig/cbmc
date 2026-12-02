/*******************************************************************\

Module: Performance findings

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: detectors for loops whose result can be computed
/// with asymptotically less work, with the expensive operation in the loop
/// or in a function it calls.
///
/// The detectors implement three classes of the finding model in
/// doc/perf-analysis/plan.md (branch perf-analysis/docs), section 4:
/// - F1 resultless iterations: a search loop keeps iterating after its only
///   result (a flag set to a constant) is fixed, so a `break` can be added
///   (CARAMEL's "Type 3" loops, Nistor et al., ICSE 2015).
/// - F2 redundant traversal: a loop calls, in every iteration, a function
///   whose cost is linear in the size of an object that the loop does not
///   modify (CLARITY's redundant traversals, Olivo et al., PLDI 2015), e.g.
///   `for(i = 0; i < strlen(s); ++i)`, or a function that walks the rest of
///   the chain the loop climbs.
/// - F4 quadratic accumulation: each iteration appends to a buffer at a cost
///   linear in the current size of the buffer (strcat into the same buffer,
///   `realloc` growing by a constant, or a callee that walks a list to
///   append to it).
/// - F7 accumulation quadratic: each iteration walks a collection, at a cost
///   linear in its current size, and grows the same collection by a
///   constant (a search before an insertion, inserting into a sorted array,
///   an inner loop over the items the outer loop collected); the walk and
///   the growth may be in different callees, several calls down, or behind
///   a function pointer.
/// - C1 expensive work under a lock (with --perf-critical-sections): a
///   critical section contains input-dependent loops, input/output, system
///   calls, sleeping calls or allocation (perf_critical_sections.h).
///
/// Each finding records the side conditions that make it valid and how they
/// were established: by a sound static footprint analysis (`proven`), by a
/// bounded model check of two consecutive iterations (`bounded`), or only
/// under the assumption that calls with unknown effects do not interfere
/// (`assumed`). Candidates that fail a side condition are reported as
/// dropped, with the reason. With `--perf-recall`, some of them (F7 over a
/// collection rooted at a global that may grow only on some calls, F7 over
/// a size that grows by a variable amount) are reported as findings of low
/// confidence instead, separately from the others.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FINDINGS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FINDINGS_H

#include <util/json.h>
#include <util/mp_arith.h>
#include <util/source_location.h>

#include <goto-programs/goto_program.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

class goto_modelt;
class message_handlert;
class optionst;

/// How a side condition of a finding was established.
enum class perf_evidencet
{
  /// Static footprint analysis, sound up to the library effect tables and in
  /// the absence of concurrent writers.
  PROVEN,
  /// Bounded model check over two consecutive loop iterations from an
  /// arbitrary loop state (with bounded object sizes).
  BOUNDED,
  /// Valid only if calls with unknown effects do not modify the objects
  /// involved; the calls are listed in the finding.
  ASSUMED,
  /// A bounded check was attempted but was inconclusive.
  UNKNOWN
};

/// \return the name used in reports for \p evidence
std::string as_string(perf_evidencet evidence);

/// The size category of a finding (requirement R2 of the plan: report large
/// savings only), from the loop's trip count and the work per iteration.
enum class perf_size_categoryt
{
  /// Both the trip count and the work per iteration (or, for F1, the trip
  /// count) can grow with the input: a large-saving candidate.
  LARGE,
  /// The trip count or the work per iteration is bounded by a constant or by
  /// small inputs (the command line): not reported by default.
  SMALL,
  /// Neither shown: the size is not known.
  UNKNOWN
};

/// \return "large", "small" or "unknown"
std::string as_string(perf_size_categoryt category);

/// What a finding's loop repeats, for the size gating.
struct perf_workt
{
  enum class kindt
  {
    /// Iterations of constant cost that an early exit saves (F1): the
    /// saving is O(n) -> O(k).
    ITERATIONS,
    /// Work that grows with the number of iterations (an accumulation, or
    /// a walk of the chain the loop climbs): O(n^2) -> O(n).
    QUADRATIC,
    /// A traversal of an object per iteration (F2): O(n*m) -> O(n+m).
    TRAVERSAL,
    /// A search of a collection per iteration by an inner loop (F6):
    /// O(n*m) -> O(n+m), categorised by the trip count.
    SEARCH
  };
  kindt kind = kindt::QUADRATIC;
  /// TRAVERSAL: the call that traverses, the pointer to the traversed
  /// object and the length argument, if any (nil otherwise).
  std::optional<goto_programt::const_targett> site;
  exprt pointer;
  exprt length;
};

/// The result of the size gating of a finding.
struct perf_size_gatet
{
  perf_size_categoryt category = perf_size_categoryt::UNKNOWN;
  /// Why the finding is small or of unknown size.
  std::string reason;
  /// The estimated saving as a degree difference, e.g. `O(n*m) -> O(n+m)`.
  std::string saving;
  /// The trip count and the work per iteration, with their symbolic sizes.
  std::string trip_count;
  std::string work;
  /// The sources the sizes depend on.
  std::vector<std::string> evidence;
};

/// A limit on the size of an F7 finding's collection: the collection only
/// grows while a counter is below it.
struct perf_finding_capt
{
  /// The value of the limit, if known: a constant, or the default of a
  /// configuration value.
  std::optional<mp_integer> value;
  /// What is compared with what, and where.
  std::string text;
};

/// One finding or one dropped candidate.
struct perf_findingt
{
  /// F1, F2, F4, F7 or C1.
  std::string finding_class;
  /// The function containing the loop.
  irep_idt function;
  /// The header of the loop.
  source_locationt loop_location;
  /// The expensive call, the accumulation, or the result assignment.
  source_locationt site_location;
  /// The called function, if any.
  irep_idt callee;
  /// The expensive operation as source text, e.g. `strlen(s)`.
  std::string operation;
  /// Work per iteration and number of iterations, if known.
  std::string size_expression;
  /// The proposed rewrite.
  std::string fix;
  perf_evidencet evidence = perf_evidencet::PROVEN;
  /// Assumptions and other details (e.g. calls assumed not to interfere).
  std::vector<std::string> notes;
  /// True if an optimising compiler can probably perform the rewrite itself
  /// (the loop contains no calls other than pure ones, and no writes to
  /// memory), so the saving may already be realised in the binary.
  bool compiler_may_hoist = false;
  /// For dropped candidates: why the candidate was dropped.
  std::string reason;
  /// What the loop repeats (set by the detectors, used by the gating).
  perf_workt work;
  /// F7: the limit on the collection's size, if one of known value was
  /// found (perf_gatingt makes the finding small if it is small).
  std::optional<perf_finding_capt> cap;
  /// The size gating, if it was run.
  std::optional<perf_size_gatet> size;
  /// If set, the size gating does not make the finding a large-saving
  /// candidate, for this reason: the category is unknown instead of large
  /// (a form of the pattern whose findings were rarely large savings).
  std::optional<std::string> not_large;
  /// If set, the finding has low confidence, for this reason: a candidate
  /// that the default mode drops and that `--perf-recall` reports
  /// separately (a collection rooted at a global that may grow only on some
  /// calls, or a size that grows by a variable amount).
  std::optional<std::string> low_confidence;
  /// The callees of the direct calls in the loop (in the function for a
  /// finding without a loop) whose summaries were read from summary files,
  /// with the library of each (perf_summary_databaset): the summaries of
  /// other models that the finding may rest on.
  std::map<irep_idt, irep_idt> external_summaries;
  /// For C1 (critical sections): the ranking score, higher is more
  /// promising (see perf_critical_sections.h).
  double score = 0;
  /// For C1: the features of the critical section (an object), else null.
  jsont details;
};

/// Run the detectors on all functions of \p goto_model and write findings
/// in the format selected by \p options: `json` (with `outfile`), `sarif`
/// (file name in `sarif`), or text on standard output.
/// \param goto_model: the goto model, as read (before the CPROVER library is
///   linked and before return values are removed); a model compiled from
///   Rust by Kani is rewritten by perf_rust_lower (perf_rust.h) unless
///   `perf-no-rust` is set
/// \param options: the command-line options
/// \param message_handler: for status and error messages
/// \return a CPROVER exit code
int perf_findings(
  goto_modelt &goto_model,
  const optionst &options,
  message_handlert &message_handler);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FINDINGS_H
