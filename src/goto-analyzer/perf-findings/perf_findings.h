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
/// - S1 small input/output system calls per element (with --perf-s1): a
///   system call that moves a few bytes, syncs or flushes once per
///   iteration of a loop over data (perf_small_io.h).
/// - L layout with instance counts (with --perf-l): padding that a reorder
///   removes (L-pad), allocator size classes that a reorder or narrowing
///   avoids (L-chunk), worst-case inline buffers and buffers reserved to a
///   maximum (L-cap), and preallocation for every possible descriptor or
///   connection (P-max), ranked by the bytes saved per instance times the
///   instance evidence (perf_layout.h).
/// - RT growth and retention (with --perf-rt): insertions per request into
///   long-lived containers that nothing bounds (RT-ins, RT-cache),
///   allocations per request from long-lived pools and per-connection
///   allocators that keep a request's peak (RT-pool), and buffers that grow
///   and never shrink (RT-cap) (perf_retention.h).
/// - M1q quadratic retained copies (with --perf-m1q): each iteration of a
///   loop keeps a copy whose size grows with the iterations (a prefix, a
///   snapshot of a growing buffer, the full path of a list node), so that
///   peak memory is O(n^2) where O(n) suffices (perf_detect_m1q.cpp).
/// - M1r whole input held for one forward pass (with --perf-m1r): the
///   whole input is read into one buffer and processed by one pass that
///   only moves forward, so that peak memory is proportional to the input
///   (perf_whole_input.h).
/// - J-M memory overhead per item in JVM collections (with --perf-jm): boxed
///   numbers, small nested collections, collections as tuple keys,
///   LinkedLists only appended to and iterated, default-capacity collections
///   per small object, numbers kept as text (perf_jvm_memory.h).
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

class cmdlinet;
class goto_functionst;
class goto_modelt;
class message_handlert;
class optionst;

// clang-format off
#define OPT_PERF_FINDINGS \
  "(perf-findings)(perf-no-bmc)(perf-show-dropped)(sarif):" \
  "(perf-no-gating)(perf-show-small)(perf-bound-time-budget):" \
  "(perf-no-visibility)(perf-recall)(perf-no-rust)" \
  "(perf-show-rust-lowering)(perf-no-jvm)(perf-show-jvm-lowering)" \
  "(perf-summaries):(perf-summaries-out):(perf-skip-summarised)" \
  "(perf-address-space)(perf-address-space-only)" \
  "(perf-x1)(perf-x1-only)" \
  "(perf-s1)(perf-s1-only)" \
  "(perf-f9c-only)(perf-j1-only)" \
  "(perf-l)(perf-l-only)" \
  "(perf-rt)(perf-rt-only)" \
  "(perf-m1q)(perf-m1q-only)" \
  "(perf-m1r)(perf-m1r-only)" \
  "(perf-jm)(perf-jm-only)" \
  "(perf-threaded-clients):" \
  "(perf-summaries-meta):(perf-interface-out):(perf-callee-report):" \
  "(perf-critical-sections)(perf-critical-sections-only)" \
  "(perf-critical-sections-no-bounds)" \
  "(perf-loop-callees):(perf-client-loops):" \
  "(perf-memory-probe):" \
  "(perf-memory-facts):(perf-installed-headers):(perf-memory-facts-no-bounds)"

#define HELP_PERF_FINDINGS \
  " {y--perf-findings} \t report loops whose result could be computed with" \
  " asymptotically less work (F1 resultless iterations, F2 redundant" \
  " traversals, F4 quadratic accumulation); use with {y--json}," \
  " {y--sarif} {ufile_name}, or text output\n" \
  " {y--perf-no-gating} \t do not gate the findings of {y--perf-findings}" \
  " by size; by default, findings are classified by the trip count of the" \
  " loop and the work per iteration as large-saving candidates (both grow" \
  " with the input), small (not reported), or of unknown size\n" \
  " {y--perf-show-small} \t also list the findings with a small saving" \
  " (text output; JSON always includes them)\n" \
  " {y--perf-no-visibility} \t take every function that is not file-local" \
  " as exported, instead of reading the visibility from the ELF symbol" \
  " table of the input file\n" \
  " {y--perf-recall} \t also report, separately and with confidence" \
  " \"low\", F4 and F7 candidates that the default mode drops:" \
  " collections rooted at a global that grow only under a condition," \
  " sizes that grow by a variable amount, and collections that grow only" \
  " for a new key when the key is the same in every iteration\n" \
  " {y--perf-no-rust} \t do not rewrite the Rust std operations of a model" \
  " compiled by Kani (length accessors, searches of views) and do not" \
  " summarise them from the table of std collection operations\n" \
  " {y--perf-show-rust-lowering} \t print the rewritten functions of the" \
  " crate (those with relative source paths) and stop\n" \
  " {y--perf-no-jvm} \t do not rewrite the JDK and Kotlin collection and" \
  " string operations of a model converted from JVM bytecode (janalyzer)" \
  " and do not summarise them from the table\n" \
  " {y--perf-show-jvm-lowering} \t print the rewritten Java functions and" \
  " stop\n" \
  " {y--perf-bound-time-budget} {un} \t skip the optional parts of the loop" \
  " bound analysis of the size gating of a function after {un} seconds\n" \
  " {y--perf-no-bmc} \t do not use bounded model checking for side" \
  " conditions of {y--perf-findings}\n" \
  " {y--perf-show-dropped} \t also list candidates that failed a side" \
  " condition (text output; JSON always includes them)\n" \
  " {y--perf-summaries} {ufile}[,{ufile}...] \t use the function" \
  " summaries in the given files (written by {y--perf-summaries-out} for" \
  " other models, e.g. libraries); functions with the same code are not" \
  " analysed again\n" \
  " {y--perf-summaries-out} {ufile} \t write the function summaries of the" \
  " model to {ufile}\n" \
  " {y--perf-skip-summarised} \t do not report findings in functions whose" \
  " code is in a summary file (they were analysed with another model)\n" \
  " {y--perf-address-space} \t also report P1 findings: mappings, large" \
  " allocations and descriptors per request in multi-threaded programs\n" \
  " {y--perf-address-space-only} \t report only the P1 findings\n" \
  " {y--perf-x1} \t also report X1 findings: expensive library operations" \
  " (NSS lookups, name resolution, regular-expression compilation, locale" \
  " loads, dlopen, popen, system) per item or per request with a key that" \
  " does not change, and X1b findings: system calls on constant paths per" \
  " call of a library function that clients call in loops" \
  " ({y--perf-client-loops})\n" \
  " {y--perf-x1-only} \t report only the X1, X1b and X1p findings\n" \
  " {y--perf-s1} \t also report S1 findings: a system call that moves at" \
  " most 512 bytes (read, write, send, recv, pread, pwrite), a sync" \
  " (fsync, fdatasync), a flush (fflush), or a byte of output to a stream" \
  " without a buffer, once per iteration of a loop over data\n" \
  " {y--perf-s1-only} \t report only the S1 findings\n" \
  " {y--perf-l} \t also report L findings: struct padding that sorting" \
  " the members by alignment removes (L-pad), allocator size classes that" \
  " a reorder or a narrowing avoids (L-chunk), inline character buffers" \
  " of at least 256 bytes and heap buffers reserved to a maximum for" \
  " strings (L-cap), and allocations sized by the descriptor limit or a" \
  " configured maximum (P-max), ranked by the bytes saved per instance" \
  " times the instance evidence; with {y--perf-installed-headers}, structs" \
  " of installed headers are ranked down (an ABI change)\n" \
  " {y--perf-l-only} \t report only the L findings\n" \
  " {y--perf-rt} \t also report RT findings (memory growth and retention):" \
  " insertions per request into long-lived containers without a removal," \
  " cap or eviction (RT-ins, RT-cache), allocations per request from" \
  " long-lived pools and per-connection allocators that keep a request's" \
  " peak (RT-pool), and buffers that grow and never shrink (RT-cap)\n" \
  " {y--perf-rt-only} \t report only the RT findings\n" \
  " {y--perf-m1r} \t also report M1r findings: the whole input (a file," \
  " standard input, a socket) is read into one buffer and then processed" \
  " in one pass that only moves forward, so that peak memory grows with" \
  " the input where a bounded buffer would do\n" \
  " {y--perf-m1r-only} \t report only the M1r findings\n" \
  " {y--perf-f9c-only} \t report only the F9 findings of pattern F9c" \
  " (removals and insertions through callees, in GLib's collections, and" \
  " front consumption of a buffer by memmove), the same ones as without" \
  " the option; only the loops with a candidate call are analysed\n" \
  " {y--perf-j1-only} \t report only the F6 findings of pattern J1 (JDK" \
  " bulk operations that search a list once per item)\n" \
  " {y--perf-m1q} \t also report M1q findings: a loop that keeps, per" \
  " iteration, a copy whose size grows with the iterations (each prefix of" \
  " a path, a snapshot of a growing buffer per item), so that the copies" \
  " take quadratic memory\n" \
  " {y--perf-m1q-only} \t report only the M1q findings\n" \
  " {y--perf-jm} \t also report J-M findings in JVM models: memory overhead" \
  " per item of collections (boxed numbers, small collections nested per" \
  " key, collections as keys of fixed arity, LinkedLists that are only" \
  " appended to and iterated, default-capacity collections per small" \
  " object, numbers kept as text), ranked by the bytes per item the fix" \
  " saves times the evidence of many items\n" \
  " {y--perf-jm-only} \t report only the J-M findings; the detector-only" \
  " options {y--perf-address-space-only}," \
  " {y--perf-critical-sections-only}, {y--perf-x1-only}, {y--perf-s1-only}," \
  " {y--perf-f9c-only}, {y--perf-j1-only}, {y--perf-l-only}," \
  " {y--perf-rt-only}, {y--perf-m1q-only}, {y--perf-m1r-only} and" \
  " {y--perf-jm-only} can be combined: the findings of each selected class" \
  " are reported, and with one of them {y--perf-address-space}," \
  " {y--perf-critical-sections}, {y--perf-x1}, {y--perf-s1}, {y--perf-l}," \
  " {y--perf-rt}, {y--perf-m1q}, {y--perf-m1r} and {y--perf-jm} select" \
  " their classes as well\n" \
  " {y--perf-threaded-clients} {ufile} \t read, per function, the client" \
  " packages that start threads and call it (lines: function, count," \
  " packages separated by commas); a library's P1 finding needs that the" \
  " library starts threads or that such a client calls a function on its" \
  " path\n" \
  " {y--perf-summaries-meta} {ukey}={uvalue}[,...] \t record what the" \
  " summary files written describe (soname, source, version, build," \
  " flavour, converged); a file with flavour=alternative is used only" \
  " for names no other file has, one with converged=false with unknown" \
  " effects and cost\n" \
  " {y--perf-interface-out} {ufile} \t write the interface summary of a" \
  " shared library to {ufile}: the summaries of its exported functions," \
  " under their exported names, and the type facts of the types they" \
  " reach\n" \
  " {y--perf-callee-report} {ufile} \t write the calls to functions" \
  " without a body, by callee, with how they are described (summary" \
  " file, alias, Rust or JVM table, library table, none), to {ufile}\n" \
  " {y--perf-critical-sections} \t also report critical sections with" \
  " expensive work (C1: input/output, sleeping calls, allocation," \
  " input-dependent loops while a lock is held), ranked by a score; the" \
  " JSON report lists all critical sections in {ycriticalSections}\n" \
  " {y--perf-critical-sections-only} \t run only the critical-section" \
  " census, not the loop detectors\n" \
  " {y--perf-critical-sections-no-bounds} \t do not run the loop bound" \
  " analysis for the loops in critical sections\n" \
  " {y--perf-loop-callees} {ufile} \t write the functions without a body" \
  " that the model calls in a loop, with the file and line of each call" \
  " site, and the functions it exports, to {ufile} ({y-}: standard" \
  " output), for {y--perf-client-loops}\n" \
  " {y--perf-client-loops} {ufile} \t read, per function, the client" \
  " packages that call it in a loop (lines: function, count, packages" \
  " separated by commas); short regions of global locks on paths from" \
  " such functions rank by the number of clients, and regions on" \
  " per-object paths (from functions that free, unref, destroy or delete" \
  " an object) count the clients of those functions once more\n" \
  " {y--perf-memory-probe} {ufile} \t only write the candidates of the" \
  " memory-inefficiency probe (perf_memory_probe.h: string" \
  " representations, struct padding, small allocations, retention," \
  " duplication) to {ufile} as JSON lines ({y-} for the standard" \
  " output); no other detector runs\n" \
  " {y--perf-memory-facts} {ufile} \t only write the memory facts" \
  " (perf_memory_facts.h: allocation sites with instance evidence, P-max" \
  " sizes and retention, struct layouts, containers with insertions and" \
  " removals) to {ufile} as JSON lines ({y-} for the standard output);" \
  " no other detector runs; with {y--perf-summaries}, the facts of" \
  " library functions come from their summaries\n" \
  " {y--perf-installed-headers} {ufile} \t the headers that the package" \
  " installs, for the ABI status of struct types in" \
  " {y--perf-memory-facts} and {y--perf-l}: a directory (such as a tree's" \
  " {yusr/include}) or a file with one header path or name per line\n" \
  " {y--perf-memory-facts-no-bounds} \t do not compute the trip counts of" \
  " the loops of the instance evidence in {y--perf-memory-facts}\n"
// clang-format on

/// Set the options of perf_findings from \p cmdline (OPT_PERF_FINDINGS).
/// \throws invalid_command_line_argument_exceptiont if an option is given
///   that needs `--perf-findings` without it
void perf_findings_options(const cmdlinet &cmdline, optionst &options);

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
    SEARCH,
    /// A system call that moves a few bytes, syncs or flushes per
    /// iteration (S1): n system calls -> n/B with a buffer of B bytes,
    /// categorised by the trip count.
    SYSTEM_CALLS,
    /// A copy kept per iteration whose size grows with the iterations
    /// (M1q): peak memory O(n^2) -> O(n), categorised by the trip count.
    RETAINED_COPIES,
    /// Bytes stored per iteration (J-M): n items times the bytes per item
    /// that the fix saves, categorised by the trip count.
    MEMORY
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
  /// F1, F2, F4, F7, C1, S1, RT, M1q, ...
  std::string finding_class;
  /// The form of the class, if the finding is of a form that is reported
  /// under an existing class: "F9c" (an F9 removal or insertion through a
  /// callee, in a C library collection, or a front consumption of a buffer)
  /// or "J1" (an F6 repetition inside a JDK bulk operation); for RT the
  /// sub-rule ("RT-ins", "RT-cache", "RT-pool", "RT-cap"). Empty for the
  /// other findings.
  std::string pattern;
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
  /// For C1 (critical sections), S1, M1q and J-M: the ranking score, higher
  /// is more promising (see perf_critical_sections.h, perf_m1q_rank and
  /// perf_jvm_memory.h).
  double score = 0;
  /// For C1, S1 and M1q: the features of the finding (an object); for J-M
  /// the bytes per item and the evidence (an object); else null.
  jsont details;
  /// False for a J-M finding at a site that is executed once per call of an
  /// exported method, not in a loop: the repetition is in the callers.
  bool in_loop = true;
};

/// Replace each THROW instruction of \p goto_functions by a jump to the end
/// of its function and each CATCH instruction by a SKIP: a throw leaves the
/// function and the handlers are not entered, which is what the detectors
/// need (their analyses, such as local_may_aliast, do not take THROW and
/// CATCH). The C++ and the JVM front ends produce these instructions. Call
/// goto_functionst::update afterwards.
/// The jumps that replace a THROW get the label perf_throw_label, so that
/// M1q can tell the functions whose every path throws.
/// \param [in,out] goto_functions: the functions of the model
void perf_exceptions_to_exits(goto_functionst &goto_functions);

/// The label of the jumps that perf_exceptions_to_exits puts in place of a
/// THROW instruction.
const char *const perf_throw_label = "perf$throw";

/// Run the detectors on all functions of \p goto_model and write findings
/// in the format selected by \p options: `json` (with `outfile`), `sarif`
/// (file name in `sarif`), or text on standard output.
/// \param goto_model: the goto model, as read (before the CPROVER library is
///   linked and before return values are removed), without THROW and CATCH
///   instructions (perf_exceptions_to_exits); a model compiled from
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
