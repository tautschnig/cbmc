/*******************************************************************\

Module: Performance findings: loop footprints and detectors

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: loop footprints and the detectors for F1, F2, F4
/// and F7, which match a pattern in a loop and then check its side
/// conditions against the loop's footprint. The detectors of each class are
/// defined in perf_detect_f1.cpp, perf_detect_f2.cpp, perf_detect_f4.cpp
/// and perf_detect_f7.cpp.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_DETECTOR_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_DETECTOR_H

#include <util/mp_arith.h>

#include <analyses/natural_loops.h>

#include "perf_findings.h"
#include "perf_function_context.h"
#include "perf_jvm_memory.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class message_handlert;
class optionst;
class perf_gatingt;
class perf_small_iot;
struct perf_s1_opt;

/// Loops with at most this many iterations (a constant) are not reported.
static const std::size_t perf_small_trip_count = 64;

/// The footprint of one loop.
struct loop_contextt
{
  goto_programt::const_targett header;
  const natural_loopst::loopt *loop;
  /// Symbols assigned as a whole.
  std::set<irep_idt> assigned;
  /// Symbols of which a part (element or member) is assigned.
  std::set<irep_idt> partially_assigned;
  /// Symbols declared in the loop.
  std::set<irep_idt> declared;
  /// Assignments and calls whose left-hand side is not a symbol.
  std::vector<goto_programt::const_targett> memory_writes;
  std::vector<goto_programt::const_targett> calls;
  /// Instructions with an edge back to the header.
  std::vector<goto_programt::const_targett> latches;
  /// Instructions not handled by the footprint (assembly, threads).
  std::vector<goto_programt::const_targett> unhandled;

  bool contains(goto_programt::const_targett t) const
  {
    return loop->contains(t);
  }
};

/// Why a side condition failed.
struct interferencet
{
  /// If true, calls with unknown effects are not counted, but recorded in
  /// assumed_callees.
  bool ignore_unknown_calls = false;
  /// If true (with ignore_unknown_calls), calls with unknown effects that
  /// are passed the object are judged by the writes their summaries know
  /// of (they have bodies, whose callees' effects are partly unknown); the
  /// rest is an assumption, recorded in assumed_callees.
  bool trust_summaries = false;
  bool found = false;
  std::string reason;
  /// True if all interfering writes are direct assignments through the
  /// same base pointer as the traversed one (so a bounded check can decide
  /// whether they change the result).
  bool direct_writes_only = true;
  std::set<std::string> assumed_callees;

  void add(const std::string &why, bool direct)
  {
    if(!found)
      reason = why;
    found = true;
    direct_writes_only &= direct;
  }
};

/// \return the path \p path of a callee in terms of the call's argument
///   \p argument, as text
std::string argument_path_text(const perf_patht &path, std::string argument);

/// \param path: a path of a callee's summary
/// \param arguments: the arguments of a call of the callee
/// \param ns: the namespace
/// \return the expression that \p path is rooted at in the caller: the
///   argument for a path rooted at a parameter, the address of the global
///   for a path rooted at a global; none if there is no such argument
std::optional<exprt> f7_base(
  const perf_patht &path,
  const exprt::operandst &arguments,
  const namespacet &ns);

/// \return \p path of a callee's summary rooted at the parameter that
///   f7_base returns the argument of: a path rooted at a global becomes one
///   rooted at a parameter pointing to the global
perf_patht f7_callee_path(const perf_patht &path);

/// \param call: a function call
/// \param removing: the functions whose summaries have a removal fact
///   (function_summaryt::removals)
/// \return true if F9c (perf_detectort::detect_f9c) may report \p call: it
///   calls a function of the C removal table, memmove or a function in
///   \p removing, or it calls through a pointer and \p removing is not
///   empty; detect_f9c reports no other calls
bool perf_f9c_candidate(
  goto_programt::const_targett call,
  const std::set<irep_idt> &removing);

/// The detectors, run per function.
class perf_detectort
{
public:
  perf_detectort(
    const goto_modelt &goto_model,
    const function_contextt &context,
    const optionst &options,
    message_handlert &message_handler,
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped)
    : goto_model{goto_model},
      context{context},
      options{options},
      message_handler{message_handler},
      findings{findings},
      dropped{dropped}
  {
  }

  /// Run all detectors on all loops.
  void operator()();

  /// If set, findings are gated by size (perf_gating.h).
  perf_gatingt *gating = nullptr;
  /// If set, the S1 findings are gated by this gating instead of `gating`
  /// (with a time budget of the loop bound analysis of their own).
  perf_gatingt *s1_gating = nullptr;
  /// If set, the M1q findings are gated by this gating instead of `gating`
  /// (with a time budget of the loop bound analysis of their own, so that
  /// they do not change the size categories of the other findings).
  perf_gatingt *m1q_gating = nullptr;

  /// The appends with a cache of the model and of the summary files read
  /// (F8); none if not set.
  const std::set<perf_cached_appendt> *cached_appends = nullptr;

  /// If set, the detector for S1 runs (perf_small_io.h).
  const perf_small_iot *small_io = nullptr;
  /// If set (detector-only options), the loop detectors do not run: only
  /// S1 (if `small_io` is set) and F9c (if `f9c_only` is set).
  bool detectors_only = false;
  /// If set (`--perf-f9c-only`): the functions whose summaries have a
  /// removal fact. Only the F9c findings and dropped candidates are kept,
  /// and only the loops with a call that F9c may report (perf_f9c_candidate)
  /// are analysed, by F9c and by the detectors whose findings F9c does not
  /// repeat (F7 and F9, and F4, whose findings F7 does not repeat), so that
  /// the F9c findings are those of a run of all detectors. The S1 findings
  /// (with `small_io`) are kept as well.
  const std::set<irep_idt> *f9c_only = nullptr;
  /// If set (`--perf-m1q` or `--perf-m1q-only`), the detector for M1q runs
  /// in every loop (perf_detect_m1q.cpp), also with `detectors_only`.
  bool m1q = false;
  /// If set (`--perf-jm`, `--perf-jm-only`): the J-M candidates of the
  /// function (perf_jvm_memory.h). Those whose site is in a loop are
  /// reported in their innermost loop and gated by its trip count; with the
  /// detector-only options, only the loops with such a site are analysed.
  const std::vector<perf_jm_candidatet> *jm_candidates = nullptr;
  /// If set, the J-M findings are gated by this gating instead of `gating`.
  perf_gatingt *jm_gating = nullptr;

  std::size_t loops = 0;
  std::size_t bmc_checks = 0;
  double bmc_seconds = 0;

protected:
  const goto_modelt &goto_model;
  const function_contextt &context;
  const optionst &options;
  message_handlert &message_handler;
  std::vector<perf_findingt> &findings;
  std::vector<perf_findingt> &dropped;

  natural_loopst natural_loops;
  /// The innermost loop of each instruction.
  std::map<
    goto_programt::const_targett,
    goto_programt::const_targett,
    goto_programt::target_less_than>
    innermost;
  /// Local variables whose address escapes to a call with unknown effects
  /// or to memory.
  std::set<irep_idt> escaped;
  /// Local pointer variables whose value is stored to memory, to a global,
  /// or passed to a call with unknown effects other than as the first
  /// argument of an accumulating call.
  std::set<irep_idt> escaped_values;

  loop_contextt make_loop_context(
    goto_programt::const_targett header,
    const natural_loopst::loopt &loop) const;
  void compute_escaped();

  /// Record in \p result the writes of \p loop (other than \p skip) that
  /// may modify the object \p pointer points to at \p at.
  void object_interference(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &pointer,
    goto_programt::const_targett skip,
    interferencet &result) const;
  /// \return true if the assignment \p t may modify the object \p pointer
  ///   points to (with targets \p target and, if it is a struct, members
  ///   \p fields); sets \p entry_alias_only if only because both may point
  ///   to objects that existed on entry
  bool write_may_modify(
    goto_programt::const_targett t,
    const exprt &pointer,
    const pointer_targetst &target,
    const std::set<perf_fieldt> &fields,
    bool &entry_alias_only) const;
  /// Record in \p result if call \p t may modify the object \p pointer
  ///   points to (as for write_may_modify).
  void call_interference(
    goto_programt::const_targett t,
    const exprt &pointer,
    const pointer_targetst &target,
    const std::set<perf_fieldt> &fields,
    interferencet &result) const;
  /// Record in \p result the writes of \p loop that may write one of the
  /// members \p fields, other than \p skip and calls of \p skip_callees.
  /// Calls with unknown effects that are passed a pointer that may alias
  /// \p pointer (if given) count as writes; others are assumed not to write
  /// if result.ignore_unknown_calls.
  void field_interference(
    const loop_contextt &loop,
    const std::set<perf_fieldt> &fields,
    const exprt *pointer,
    goto_programt::const_targett skip,
    const std::set<irep_idt> &skip_callees,
    interferencet &result) const;
  /// \return true if call \p t is passed \p pointer, or a pointer with
  ///   known targets that may alias it
  bool
  passes_object(goto_programt::const_targett t, const exprt &pointer) const;
  /// \return true if \p pointer may only point to local variables of the
  ///   function whose address does not escape
  bool private_locals_only(goto_programt::const_targett t, const exprt &pointer)
    const;
  bool value_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &expr,
    goto_programt::const_targett skip,
    interferencet &result) const;
  bool address_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &object,
    goto_programt::const_targett skip,
    interferencet &result) const;

  bool lvalue_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett at,
    const exprt &lvalue,
    interferencet &result) const;

  bool executed_every_iteration(
    const loop_contextt &loop,
    goto_programt::const_targett t) const;
  bool continues_iterating(
    const loop_contextt &loop,
    goto_programt::const_targett t) const;
  bool live_after(const loop_contextt &loop, const irep_idt &identifier) const;
  std::string iterations(
    const loop_contextt &loop,
    std::optional<goto_programt::const_targett> call,
    const std::string &operation) const;
  bool compiler_may_hoist(const loop_contextt &loop) const;
  std::optional<mp_integer>
  constant_trip_count(const loop_contextt &loop) const;
  std::optional<bool> small_object(
    goto_programt::const_targett t,
    const exprt &pointer,
    const std::optional<exprt> &length) const;
  bool assigned_only_from(
    const loop_contextt &loop,
    const exprt &variable,
    goto_programt::const_targett call) const;

  perf_findingt make_record(
    const char *finding_class,
    const loop_contextt &loop,
    goto_programt::const_targett site) const;
  std::string call_text(goto_programt::const_targett call) const;

  void detect_f1(const loop_contextt &loop);
  /// J-M: report the candidates (jm_candidates) whose innermost loop is
  /// \p loop.
  void detect_jm(const loop_contextt &loop);
  /// F2: \p call (in every iteration of \p loop) traverses an object
  /// that the loop does not modify.
  void detect_f2(const loop_contextt &loop, goto_programt::const_targett call);
  /// \return true if all arguments of \p call are invariant in \p loop;
  ///   otherwise the reasons are in \p why
  bool arguments_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    interferencet &why) const;
  /// An argument traversed by an F2 candidate call that the loop does not
  /// modify, and how that was established.
  struct f2_candidatet
  {
    const perf_traversed_argumentt *traversed;
    perf_evidencet evidence;
    /// The callees assumed not to modify the traversed object.
    std::set<std::string> assumed;
  };
  /// What f2_search found about the traversed arguments of a call.
  struct f2_searcht
  {
    /// The first argument proven invariant, else the first assumed so.
    std::optional<f2_candidatet> best;
    /// Why the first argument checked is not proven invariant.
    std::string first_reason;
    /// True if some traversed object is not known to be small.
    bool any_large = false;
    /// An argument whose object only the loop's direct writes may modify
    /// (a bounded check can decide whether they change the result).
    std::optional<std::size_t> bmc_argument;
  };
  /// Check which arguments that \p call traverses according to
  /// \p traversal are invariant in \p loop.
  f2_searcht f2_search(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_traversalt &traversal) const;
  /// Run a bounded check of whether the writes to the object
  /// search.bmc_argument points to change the result of \p call.
  /// \return the candidate, if the check is run and does not fail;
  ///   otherwise record.reason says why the candidate is dropped
  std::optional<f2_candidatet> f2_bounded_check(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_traversalt &traversal,
    const f2_searcht &search,
    perf_findingt &record);
  /// F2: \return the argument of \p call, other than the one that
  ///   \p traversed traverses, whose value or (for a pointer) whose pointee
  ///   changes in \p loop, if \p loop also stops on the call's result: the
  ///   call compares the loop's own items with the traversed object (a
  ///   search, not a repeated traversal); nothing if an argument is the
  ///   call's previous result (an iterator, which may restart its walk)
  std::optional<std::string> f2_search_partner(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_traversed_argumentt &traversed) const;
  /// Complete \p record, an F2 finding for \p candidate (evidence, notes,
  /// cost and fix), and report it.
  void f2_report(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_traversalt &traversal,
    const f2_candidatet &candidate,
    bool all_invariant,
    bool all_assumed_invariant,
    perf_findingt &record);
  /// F2: \p call walks a chain from the loop's cursor via the link that the
  /// loop follows itself.
  /// \return true if \p call was handled (reported or dropped)
  bool detect_f2_climb(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_traversalt &traversal);
  /// \return true if the object reached from \p pointer through the members
  ///   of \p traversed (a traversal by a callee) does not change in \p loop;
  ///   otherwise the reason is in \p why
  bool path_traversal_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_traversed_argumentt &traversed,
    const exprt &pointer,
    interferencet &why) const;
  /// Fill in the cost and fix of an F2 finding.
  void f2_texts(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_traversalt &traversal,
    const perf_traversed_argumentt &traversed,
    bool all_invariant,
    bool all_assumed_invariant,
    perf_findingt &record) const;
  /// \return a description of what \p traversed traverses, for argument
  ///   \p pointer
  std::string traversed_text(
    const perf_traversed_argumentt &traversed,
    const exprt &pointer) const;
  void detect_f4(const loop_contextt &loop, goto_programt::const_targett call);
  /// F8 (perf_detect_f8.cpp): assignments of the function that invalidate
  /// the cache of an append with a cache (function_summaryt::
  /// cached_appends) of another function, so that the next append copies
  /// the whole text.
  void detect_f8();
  /// F9: a call in \p loop removes or inserts at the front of an
  /// array-backed collection (perf_detect_f9.cpp).
  void detect_f9(const loop_contextt &loop);
  /// F9c (perf_detect_f9.cpp): a call in \p loop removes an item from, or
  /// inserts one at a position into, the same collection in every
  /// iteration at a cost linear in its size, through a callee (the
  /// removals of its summary, function_summaryt::removals), or through a
  /// function of the C library tables (GLib's arrays, lists and strings,
  /// perf_library_removal), or moves the rest of a buffer to its start
  /// (`memmove(b, b + k, len - k)`, a consumption of the front).
  void detect_f9c(const loop_contextt &loop);
  /// F9c: the call \p call of \p loop removes from or inserts into the
  /// collection at \p base (with \p path, in terms of the callee
  /// \p callee): report it, or drop it with the reason.
  void f9c_report(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const irep_idt &callee,
    const exprt &base,
    const perf_patht &summary_path,
    const perf_removalt &removal,
    bool direct);
  /// The loops and calls reported by F9 and F9c (one finding per call).
  std::set<std::pair<unsigned, unsigned>> f9_reported;
  void detect_f2_tail(const loop_contextt &loop);
  /// \return the assignment or call in \p loop that replaces the whole
  ///   local object that \p pointer points to (`parts = Vec::new()`), if
  ///   one runs before \p site on every path from the loop's header: the
  ///   collection is created anew in each iteration
  std::optional<goto_programt::const_targett> fresh_in_iteration(
    const loop_contextt &loop,
    const exprt &pointer,
    goto_programt::const_targett site) const;
  /// F8: \p assignment sets a cache member to the value for which an append
  /// copies.
  void detect_f8_invalidation(goto_programt::const_targett assignment);
  /// F8: \p assignment redirects a pointer member to a temporary object,
  /// which the function restores afterwards, without restoring the cache
  /// that appends through the member overwrite.
  void detect_f8_redirect(goto_programt::const_targett assignment);
  /// F8: a finding at \p site, of the function (no loop).
  perf_findingt f8_record(goto_programt::const_targett site) const;
  /// F4: \p call appends at the end of a buffer that the loop computes with
  /// a traversal of the buffer, e.g. `strcpy(buf + strlen(buf), x)`.
  /// \return true if \p call was handled (reported or dropped)
  bool detect_f4_end_scan(
    const loop_contextt &loop,
    goto_programt::const_targett call);
  /// F4: \p call, of a formatted-output function described by
  /// \p formatter, prints its destination buffer into itself, as in
  /// `sprintf(buf, "%s...", buf, ...)`.
  void detect_f4_self_format(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_formattert &formatter);
  /// F4: \p call, of a library function that appends to a string or list
  /// as described by \p accumulator, accumulates into the same object in
  /// every iteration of \p loop.
  void detect_f4_library(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_accumulatort &accumulator);
  /// \return the reason, if \p loop writes to the start of the buffer that
  ///   \p target points to
  std::optional<std::string>
  f4_buffer_reset(const loop_contextt &loop, const exprt &target) const;
  /// \return the reason, if a call in \p loop other than \p call may
  ///   overwrite or free the buffer that \p target points to (\p rebound:
  ///   the buffer is only held in a variable assigned from \p call); calls
  ///   with unknown effects that may be passed the buffer are added to
  ///   \p assumed
  std::optional<std::string> f4_buffer_calls(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const exprt &target,
    bool rebound,
    std::set<std::string> &assumed) const;
  /// F4: \return the size in bytes of the largest object \p pointer may
  ///   point to at \p t, if it only points to arrays of known size
  std::optional<mp_integer> f4_fixed_array_size(
    goto_programt::const_targett t,
    const exprt &pointer) const;
  /// F4: \p call accumulates (according to its callee's summary) into an
  /// object that is the same in every iteration of \p loop.
  /// \return true if a finding was reported
  bool detect_f4_callee(
    const loop_contextt &loop,
    goto_programt::const_targett call);
  /// F4: as detect_f4_callee, for accumulation \p fact of \p summary.
  /// \return true if a finding was reported
  bool detect_f4_accumulation(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const function_summaryt &summary,
    const perf_accumulation_factt &fact);
  /// \return true if the object that \p call accumulates into according to
  ///   \p fact is the same in every iteration of \p loop; otherwise the
  ///   reason is in \p why
  bool accumulation_target_invariant(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const function_summaryt &summary,
    const perf_accumulation_factt &fact,
    interferencet &why) const;
  /// \return the reason, if a function in \p growing that increases
  ///   \p counter also resets or decreases it, or (if \p bounded) compares
  ///   it with a constant capacity
  std::optional<std::string> growth_limited(
    const perf_patht &counter,
    const std::set<irep_idt> &growing,
    bool bounded = true) const;
  /// The loops and calls that F4 reported, by location number: F7 does not
  /// report them again.
  std::set<std::pair<unsigned, unsigned>> f4_reported;
  /// The loops and collections that F7 reported (one finding each).
  std::set<std::pair<unsigned, std::string>> edited;
  void detect_f4_realloc(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_accumulatort &accumulator);

  /// A collection that a call in a loop walks (in time linear in its size)
  /// or grows, according to the summary of a callee.
  struct f7_sitet
  {
    goto_programt::const_targett call;
    /// The function whose summary has the fact: the callee, or a candidate
    /// of a call through a function pointer.
    irep_idt callee;
    bool through_pointer = false;
    /// The argument that the path is rooted at.
    exprt base;
    /// The collection, in terms of the callee's parameters (rooted at the
    /// parameter that `base` is the argument of).
    perf_patht path;
    /// The collection as the callee's summary names it (rooted at a
    /// parameter, or at a global).
    perf_patht summary_path;
    /// For a growth: the increment.
    std::string increment;
    /// For a walk: the bucket array, if the collection is a bucket.
    std::optional<perf_buckett> bucket;
    /// For a growth: true if `call` is an assignment of the loop itself
    /// that increases the size (`array->nr++`), not a call.
    bool own = false;
  };
  /// \return the growth of the size that \p walk walks by an increment in
  ///   the loop's own code (`array->nr++` after a search in a callee), on
  ///   a path that continues iterating and is not one-time
  std::optional<f7_sitet>
  f7_own_growth(const loop_contextt &loop, const f7_sitet &walk) const;
  /// \return true if a write to \p lhs may modify the integer member
  ///   \p size: a write of that member, of a struct that contains it, or
  ///   a write of an integer through a pointer if the member's address is
  ///   taken (field-based, see perf_path.h)
  bool f7_may_write_size(const exprt &lhs, const perf_fieldt &size) const;
  /// \return the collections that the calls in \p loop walk or (if
  ///   \p growth) grow; growths only from calls that repeat (they continue
  ///   iterating and are not on a one-time path)
  std::vector<f7_sitet> f7_sites(const loop_contextt &loop, bool growth) const;
  /// \return whether \p path (in a summary) is an F7 collection: true for
  ///   a list whose head (a pointer to a struct) is loaded from memory,
  ///   false for an integer member or an integer that a member points to
  ///   (a size); nothing otherwise
  /// \param base: the argument that \p path is rooted at, if known: a path
  ///   that only dereferences it (`**pp`, or a list rooted at a global) is
  ///   a list if the argument points to a pointer to a struct
  std::optional<bool>
  f7_list(const perf_patht &path, const exprt &base = nil_exprt{}) const;
  /// \return true if an inner loop of \p loop contains both \p a and \p b
  bool in_inner_loop(
    const loop_contextt &loop,
    goto_programt::const_targett a,
    goto_programt::const_targett b) const;
  /// \return true if every assignment to \p identifier in \p loop only
  ///   runs while it is NULL (`if(p == NULL) p = create();`)
  bool
  lazily_assigned(const loop_contextt &loop, const irep_idt &identifier) const;
  /// \return the reason, if a call in \p loop resets or (if \p decreases)
  ///   decreases the collection of \p walk
  std::optional<std::string> f7_limited(
    const loop_contextt &loop,
    const f7_sitet &walk,
    bool decreases = true) const;
  /// \return true if every call in \p loop that decreases the collection of
  ///   \p walk only truncates it (function_summaryt::truncated_fields)
  bool
  f7_truncations_only(const loop_contextt &loop, const f7_sitet &walk) const;
  /// The F7 findings by loop and call (location numbers), as indices into
  /// `findings`; those of low confidence (`--perf-recall`) separately, so
  /// that they never take the place of a finding of the default mode.
  std::map<std::pair<unsigned, unsigned>, std::size_t> f7_reported;
  std::map<std::pair<unsigned, unsigned>, std::size_t> f7_low_reported;
  /// \return the one-time region of \p loop (perf_once_region with local
  ///   flags, within the loop), computed once per loop
  const std::set<unsigned> &once_region(const loop_contextt &loop) const;
  mutable std::map<unsigned, std::set<unsigned>> once_regions;
  /// \return true if `--perf-recall` is set: candidates that the default
  ///   mode drops for some reasons are reported with low confidence
  bool recall() const;
  /// When a growth of an F7 candidate grows its collection, in terms of a
  /// loop (conditional growth): the condition of the growing callee's
  /// summary (perf_growth_conditiont), combined with a test in the loop of
  /// the result of the walking call (a lookup in the loop:
  /// `if(!find(c, k)) add(c, k);`).
  struct f7_conditiont
  {
    /// False if the condition is not known (the growth may happen only on
    /// some paths).
    bool known = false;
    perf_growth_conditiont::kindt kind = perf_growth_conditiont::kindt::GUARDED;
    bool also_guarded = false;
    /// NEW_KEY: the arguments (with their calls) that the key depends on,
    /// and whether it depends on something else.
    std::vector<std::pair<goto_programt::const_targett, exprt>> key;
    bool key_other = false;
    /// The condition as text.
    std::string text;
  };
  /// \return the condition of \p growth in \p loop, for the walk \p walk
  f7_conditiont f7_condition(
    const loop_contextt &loop,
    const f7_sitet &walk,
    const f7_sitet &growth) const;
  /// \return the condition of a lookup in \p loop: \p search, a call of
  ///   \p callee whose cost is linear in \p path (of its summary), and a
  ///   test of its result on whose one edge \p growth runs; combined with
  ///   \p inner, the condition of \p growth itself
  std::optional<f7_conditiont> f7_lookup(
    const loop_contextt &loop,
    goto_programt::const_targett search,
    const irep_idt &callee,
    const perf_patht &path,
    const f7_sitet &growth,
    const f7_conditiont &inner) const;
  /// \return the condition of the growth of \p path (of \p callee's
  ///   summary) at \p call, with the key in terms of its arguments
  f7_conditiont callee_growth_condition(
    goto_programt::const_targett call,
    const irep_idt &callee,
    const perf_patht &path) const;
  /// \return the condition of the append of \p fact by \p callee at
  ///   \p call in \p loop: the callee's, or a lookup of the same list in
  ///   the loop whose result the append depends on
  f7_conditiont f4_condition(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const irep_idt &callee,
    const perf_accumulation_factt &fact) const;
  /// \return true if the key of \p condition (a NEW_KEY growth) is the
  ///   same in every iteration of \p loop: constants, and arguments whose
  ///   value (and, for pointers, whose pointee) the loop does not change
  bool f7_key_invariant(
    const loop_contextt &loop,
    const f7_conditiont &condition) const;
  /// F7: a call in \p loop walks a collection that the loop grows.
  void detect_f7(const loop_contextt &loop);
  /// F7: check the side conditions of \p walk and \p growth (by the calls
  ///   of \p growing) in \p loop and report the finding or drop it.
  void f7_report(
    const loop_contextt &loop,
    const f7_sitet &walk,
    const f7_sitet &growth,
    const std::set<irep_idt> &growing);
  /// F7: the side conditions of f7_report that concern the collection's
  ///   identity in \p loop: the pointers on the way to it and the size are
  ///   not written, and the object is the same in every iteration (else
  ///   the reason); updates the evidence and notes of \p record
  std::optional<std::string> f7_judge(
    const loop_contextt &loop,
    const f7_sitet &walk,
    const f7_sitet &growth,
    const std::set<irep_idt> &growing,
    const std::string &text,
    perf_findingt &record) const;
  /// F7: if \p loop switches or writes the collection of \p walk (assigns
  ///   the pointer it is reached through, writes a member on the way to it,
  ///   or calls a function that may write one) only on some paths, the
  ///   instructions of \p loop on the cycles through the walk and the
  ///   growth that avoid all of them, with the lines of those avoided as
  ///   text; instructions on every such cycle are not avoided
  std::optional<std::pair<natural_loopst::loopt, std::string>>
  f7_without_switches(
    const loop_contextt &loop,
    const f7_sitet &walk,
    const f7_sitet &growth) const;
  /// F7, within one function: an inner loop of \p loop runs a number of
  ///   times that \p loop increases.
  void detect_f7_nested(const loop_contextt &loop);
  /// F7, nested loops: the inner loop \p inner (with header
  /// \p inner_header) of \p loop is a counted loop with bound \p bound, a
  /// size in memory that a call of \p loop grows by a constant.
  /// \return true if a finding was reported
  bool detect_f7_nested_size(
    const loop_contextt &loop,
    goto_programt::const_targett inner_header,
    const natural_loopst::loopt &inner,
    const exprt &bound);
  /// F7, nested loops: \return the reason, if the size \p name that
  ///   \p growth grows in \p loop does not accumulate: the growing function
  ///   also resets or decreases it (growth_limited), a call of the loop
  ///   resets or decreases it (f7_limited), or the loop writes it
  std::optional<std::string> f7_nested_size_limited(
    const loop_contextt &loop,
    const f7_sitet &growth,
    const std::string &name) const;
  /// The inner loops that detect_f7_nested reported, by the location
  /// numbers of the outer and inner loop headers.
  std::set<std::pair<unsigned, unsigned>> f7_nested;
  /// F6: \return true if a call of \p callee whose traversal \p candidate
  ///   is loop invariant, but whose comparison key varies, searches a
  ///   collection: a function with a body (not a library function, which
  ///   compares strings or buffers) that walks a list or a collection
  ///   reached through members of its argument
  bool
  f6_search_call(const irep_idt &callee, const f2_candidatet &candidate) const;
  /// F6: \return true if \p key, the side of a comparison at \p at in an
  ///   inner loop of \p loop that does not read the inner loop's items
  ///   (through its counters or cursors \p ivs), can be the key of a
  ///   search: not a constant (after simplification), not computed from
  ///   \p ivs, and not the same in every iteration of \p loop or of a
  ///   loop that contains it (f6_value_changes)
  bool f6_key_varies(
    const loop_contextt &loop,
    const std::set<irep_idt> &ivs,
    const exprt &key,
    goto_programt::const_targett at) const;
  /// F6: \return true if the value of \p key at \p at, or (for a pointer:
  ///   `&value`, `line + 1`) the object it points to, may differ between
  ///   iterations of \p loop
  bool f6_value_changes(
    const loop_contextt &loop,
    const exprt &key,
    goto_programt::const_targett at) const;
  /// F6: \return true if the counted inner loop \p inner of \p loop, with
  ///   counter \p counter, makes one pass with \p loop instead of searching
  ///   from the start of the collection in every iteration: the counter is
  ///   never restarted in \p loop (`src`, `p`, `i` advanced by both loops),
  ///   or every restart is at a cursor of \p loop that \p loop then moves
  ///   to where the inner loop stopped (`eol = buffer; ...; buffer = eol +
  ///   1`, `j = i; ...; i += j - i`)
  bool f6_one_pass(
    const loop_contextt &loop,
    const natural_loopst::loopt &inner,
    const irep_idt &counter) const;
  /// F6: \return the first conditional jump of \p inner (an inner loop of
  ///   \p loop) whose condition compares, with `==` or `!=`, an item that
  ///   \p inner reads through \p ivs with a key that varies
  ///   (f6_key_varies), or the result of a call that is passed such an item
  ///   with an argument that is such a key (`strcmp(q->name, key) == 0`)
  std::optional<goto_programt::const_targett> f6_key_comparison(
    const loop_contextt &loop,
    const natural_loopst::loopt &inner,
    const std::set<irep_idt> &ivs) const;
  /// F6: an inner loop of \p loop searches a collection that \p loop does
  ///   not grow (a counted loop with a bound that \p loop does not change,
  ///   or the items before \p loop's index, or a list walk from a head
  ///   that \p loop does not change), comparing its items with a key.
  void detect_f6(const loop_contextt &loop);
  /// F7: the limit on the collection of \p walk, which \p growth grows in
  ///   \p loop: a limit that the growing callee compares the size, or a
  ///   counter that the loop increases, with before the growth; one that
  ///   the loop itself checks before the growing call; or a constant that a
  ///   call in the loop compares the size with. The smallest known one.
  std::optional<perf_finding_capt> f7_cap(
    const loop_contextt &loop,
    const f7_sitet &walk,
    const f7_sitet &growth) const;
  /// \return the limits that \p loop checks (in a branch of the loop) before
  ///   it reaches \p target, whose counter is \p size or increases in
  ///   every iteration that reaches \p target; \p size is the path of the
  ///   collection's size or counter, in terms of the function
  std::vector<perf_finding_capt> f7_loop_caps(
    const loop_contextt &loop,
    goto_programt::const_targett target,
    const std::optional<perf_patht> &size,
    const exprt &size_expression) const;
  /// \return true if a call in \p loop or an assignment of the loop
  ///   increases \p counter (a path in terms of the function) by a
  ///   constant, unconditionally in the call's summary
  bool
  f7_counter_grown(const loop_contextt &loop, const perf_patht &counter) const;
  /// \return \p cap with its value (a constant, or the largest default the
  ///   model stores in a configuration member) and a description;
  ///   \p counter is the counter as text, \p size whether it is the
  ///   collection's size
  perf_finding_capt f7_cap_value(
    const perf_capt &cap,
    const std::string &counter,
    bool size) const;
  /// \return true if the back edge of \p loop (with header \p header) can
  ///   be taken: its condition does not simplify to false, as in the
  ///   `do { ... } while(0)` of macros
  bool iterates(
    goto_programt::const_targett header,
    const natural_loopst::loopt &loop) const;
  /// S1 (perf_detect_s1.cpp): the calls of \p loop that move a few bytes,
  ///   sync or flush per iteration (perf_small_iot::call_ops), reported at
  ///   the loop that repeats them over data.
  void detect_s1(const loop_contextt &loop);
  /// S1: \return the header of the loop that repeats \p call over data:
  ///   the innermost loop that iterates and contains it, and that is
  ///   neither a counting loop of at most perf_small_trip_count iterations
  ///   nor a retry loop; the outermost such loop if all of them are
  std::optional<goto_programt::const_targett>
  s1_reporting_loop(goto_programt::const_targett call) const;
  /// S1: report \p op, an operation of \p call in \p loop, or drop it.
  void s1_report(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_s1_opt &op);

  /// M1q (perf_detect_m1q.cpp): a call in \p loop that makes a copy (or an
  ///   allocation) in every iteration whose size grows with the
  ///   iterations, and that the loop keeps per item (stores into an array
  ///   element, a member of an object it allocates, or a container), so
  ///   that the copies take O(n^2) bytes for n iterations.
  void detect_m1q(const loop_contextt &loop);
  /// M1q: how an argument of a copy grows with the iterations of a loop.
  struct m1q_growtht
  {
    enum class kindt
    {
      /// A variable that the loop increases (a counter, a length).
      COUNTER,
      /// A pointer that the loop advances by a constant (a suffix).
      CURSOR,
      /// A member that a call in the loop, or the loop, increases.
      MEMBER,
      /// A buffer that a call in the loop appends to.
      BUFFER,
      /// A variable that the loop sets to the copy (or to an object that
      /// keeps the copy): each copy extends the previous one.
      SELF
    };
    kindt kind = kindt::COUNTER;
    /// The growing variable, member or buffer, as source text.
    std::string what;
    /// How it grows, for the notes.
    std::string how;
    /// True if it grows by a constant per iteration (or by the previous
    /// copy), false for a variable amount.
    bool constant = false;
    /// True if the growth rests on calls with unknown effects.
    bool assumed = false;
  };
  /// M1q: \return how \p expr grows with the iterations of \p loop: an
  ///   integer (a size, a length), or, if \p content, a pointer whose
  ///   pointee is copied; \p copies are the variables that hold the
  ///   results of the copies of the loop, \p growths the growths of the
  ///   loop's calls (f7_sites); \p why gets the reason if a variable or
  ///   member grows but is also reset in the loop
  std::optional<m1q_growtht> m1q_growth(
    const loop_contextt &loop,
    const exprt &expr,
    bool content,
    const std::set<irep_idt> &copies,
    const std::vector<f7_sitet> &growths,
    std::size_t depth,
    std::string &why) const;
  /// M1q: \return how the loop grows the contents of the buffer that
  ///   \p pointer (not assigned in the loop) points to, by appending to it
  std::optional<m1q_growtht> m1q_buffer_growth(
    const loop_contextt &loop,
    const exprt &pointer,
    const std::set<irep_idt> &copies,
    const std::vector<f7_sitet> &growths,
    std::size_t depth,
    std::string &why) const;
  /// M1q: \return the arguments (sources and sizes) of the copy that the
  ///   function \p function, which has a body, returns, in terms of its
  ///   parameters; none if it does not only return copies (or NULL)
  std::optional<std::vector<exprt>>
  m1q_wrapper(const irep_idt &function, std::size_t depth) const;
  /// M1q: the results of m1q_wrapper at depth 0.
  mutable std::map<irep_idt, std::optional<std::vector<exprt>>> m1q_wrappers;
  /// M1q: where the copies of a candidate go.
  struct m1q_retentiont
  {
    enum class kindt
    {
      /// Neither stored nor freed in the loop.
      NONE,
      /// Stored into the same location in every iteration.
      FIXED,
      /// Passed to a call that may keep it.
      MAYBE,
      /// Kept per item: an array element at a varying index, a member of an
      /// object the loop allocates (and keeps), a container.
      PER_ITEM,
      /// Not kept: freed in the same iteration, reallocated (one block that
      /// grows), or passed to a function that always throws.
      FREED
    };
    kindt kind = kindt::NONE;
    /// How, as source text with the line.
    std::string how;
    /// The variable that holds the items (the array, the list, the
    /// container), for the search of its release after the loop.
    std::optional<irep_idt> container;
    /// True if the retention rests on a call with unknown effects.
    bool assumed = false;

    /// \return the stronger of \p a and \p b (FREED over PER_ITEM over
    ///   MAYBE over FIXED over NONE)
    static const m1q_retentiont &
    stronger(const m1q_retentiont &a, const m1q_retentiont &b)
    {
      return static_cast<int>(b.kind) > static_cast<int>(a.kind) ? b : a;
    }
  };
  /// M1q: \return the retention of a value stored at \p lhs by \p at in
  ///   \p loop (whose copy is made by \p site): per item if the
  ///   destination changes with the iterations (an index that grows, a
  ///   pointer that the loop assigns), or the retention of the object that
  ///   the loop allocates and the value is stored into; else the same
  ///   location in every iteration
  m1q_retentiont m1q_store(
    const loop_contextt &loop,
    goto_programt::const_targett site,
    const exprt &lhs,
    goto_programt::const_targett at,
    const std::set<irep_idt> &copies,
    const std::vector<f7_sitet> &growths,
    std::size_t depth) const;
  /// M1q: \return where the values held by the variables \p values go in
  ///   \p loop (other than at \p site): freed, passed to a function that
  ///   always throws, stored (m1q_store), inserted into a container, kept
  ///   in a new object (a JVM constructor), linked into a chain, or passed
  ///   to a call that may keep them; the strongest of these
  m1q_retentiont m1q_retention(
    const loop_contextt &loop,
    goto_programt::const_targett site,
    const std::set<irep_idt> &values,
    const std::set<irep_idt> &copies,
    const std::vector<f7_sitet> &growths,
    std::size_t depth) const;
  /// M1q: \return false if \p definition (an assignment of \p variable
  ///   in a loop, or of a local it copies) is a copy whose arguments do
  ///   not mention \p variable: the loop then sets \p variable to
  ///   something that does not contain its old value (a reset), not to an
  ///   extension
  bool m1q_extends(
    goto_programt::const_targett definition,
    const irep_idt &variable,
    std::size_t depth) const;
  /// M1q: \return true if every path of \p function (a function with a
  ///   body) throws an exception: reaches a jump that replaced a THROW
  ///   (perf_throw_label) or a call of such a function (cached in
  ///   m1q_throwing)
  bool m1q_throws(const irep_idt &function, std::size_t depth) const;
  mutable std::map<irep_idt, bool> m1q_throwing;
  /// M1q: \return true if \p identifier is assigned, in \p loop, an object
  ///   that the loop allocates
  bool m1q_fresh(const loop_contextt &loop, const irep_idt &identifier) const;
  /// M1q: \return the arguments of the copy that \p call (in the loop's
  ///   function) makes and the lvalue that receives it (a variable, or a
  ///   location the call stores it to), if it is a copy
  std::optional<std::pair<std::vector<exprt>, exprt>>
  m1q_copy(goto_programt::const_targett call) const;
};

/// M1q: rank the M1q findings of \p findings (perf_detect_m1q.cpp) by their
/// size category, then whether the copies are kept past the loop or freed
/// after it, then the evidence, then whether the size grows by a constant;
/// they are moved after the other findings, highest rank first, and get a
/// note with the rank.
void perf_m1q_rank(std::vector<perf_findingt> &findings);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_DETECTOR_H
