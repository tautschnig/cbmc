/*******************************************************************\

Module: Performance findings: size gating

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: size gating (requirement R2 of
/// doc/perf-analysis/plan.md: report large savings only).
///
/// For each finding, the gating estimates two sizes:
/// - the trip count of the loop: from the loop bound analysis
///   (loop_bound_analysist, a Loopus-style difference-constraint analysis),
///   whose symbolic bound is classified by the input dependence of its
///   symbols (perf_input.h); if there is no bound, or its symbols are of
///   unknown provenance, from the loop's exit conditions: a loop that reads
///   until a read function reports the end of its input, or whose exit
///   compares with an input-dependent value, has an input-dependent trip
///   count;
/// - the work per iteration: for a traversal (F2), the size of the
///   traversed object (small if it is a short literal, a constant table or
///   a fixed-size array; otherwise the input dependence of the object and
///   of the length argument; for a callee with a body, a constant bound on
///   its loops); for an accumulation (F4) or a climbing walk, the work
///   grows with the trip count; for F1 the work per iteration is constant.
/// The finding is then a large-saving candidate if both can grow with the
/// input, small if one is bounded by a constant or by small inputs (the
/// command line), and of unknown size otherwise.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_GATING_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_GATING_H

#include "perf_detector.h"
#include "perf_input.h"

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>

class bound_exprt;
class loop_bound_analysist;
struct bound_symbolt;
class message_handlert;

/// Options of the size gating.
struct perf_gating_optionst
{
  /// Constant trip counts and object sizes up to this are small.
  std::size_t small_size = 4096;
  /// Whether to run the loop bound analysis.
  bool loop_bounds = true;
  /// Time budget (seconds) of the optional parts of the loop bound analysis
  /// of one function.
  double bound_time_budget = 2;
  /// Functions whose integer transition system has more transitions are
  /// not analysed by the loop bound analysis (their loops' trip counts come
  /// from the exit conditions only).
  std::size_t bound_max_transitions = 400;
  /// Whether the loop bound analysis uses the path-sensitive variants.
  bool bound_path_sensitive = false;
  /// Functions with more instructions are not analysed by the loop bound
  /// analysis: the translation into an integer transition system
  /// enumerates paths, which can take minutes and many GB for the largest
  /// functions (SQLite's amalgamation).
  std::size_t bound_max_instructions = 1500;
  /// ... and functions with more instructions after the loop bound
  /// analysis has inlined their loop-free callees
  /// (loop_bound_optionst::max_instructions): a Rust `quote!` expansion of
  /// fewer than 1500 instructions grows to many times that.
  std::size_t bound_max_inlined_instructions = 20000;
  /// The path limit of the translation into an integer transition system
  /// (goto_to_its_optionst::max_paths): with the default of 256, the
  /// translation of single functions of fewer than 300 instructions in
  /// libbfd took more than 25 minutes and 9 GB.
  std::size_t bound_max_paths = 32;
  /// The translation of one function into an integer transition system is
  /// abandoned after this many seconds (goto_to_its_optionst::max_seconds):
  /// with the path limit alone, the translation of one SQLite function took
  /// more than 15 minutes.
  double bound_its_seconds = 10;
  /// Once the loop bound analysis has taken this long (seconds) for one
  /// model, it is not run again; trip counts then come from the exit
  /// conditions only. The analysis of each function stops when what is
  /// left of it is used up (loop_bound_optionst::max_seconds): one function
  /// cannot take more than the whole budget.
  double bound_total_seconds = 60;
  /// If set, the functions that the model exports (perf_visibility.h): the
  /// parameters of other functions are not input.
  std::optional<std::set<irep_idt>> exported_functions;
  /// A quadratic accumulation whose collection is capped at fewer items
  /// than this is small: at K items, n steps cost O(n*K) instead of O(n),
  /// and K^2/2 walk steps for K = 10000 are 5e7 (about 0.1 s at the
  /// measured 3 ns per step of SQLite's named parameters, against 1.7 ms
  /// at K = 1000; doc/perf-analysis/spikes/s2-accumulation.md, round 2).
  std::size_t large_cap = 10000;
};

/// The size of a quantity: a trip count or the work per iteration.
struct perf_quantityt
{
  perf_size_categoryt category = perf_size_categoryt::UNKNOWN;
  /// e.g. "at most `len` iterations (O(n))", "the length of `s`"
  std::string text;
  /// Why it is small or unknown.
  std::string reason;
  std::vector<std::string> evidence;
};

/// The size gating of the findings of one model.
class perf_gatingt
{
public:
  perf_gatingt(
    const goto_modelt &goto_model,
    const namespacet &ns,
    perf_gating_optionst options,
    message_handlert &message_handler);
  ~perf_gatingt();

  /// Set finding.size for \p finding, a finding in \p loop of the function
  /// of \p context.
  /// \param context: the function
  /// \param loop: the loop of the finding
  /// \param constant_trip_count: the trip count, if the loop is a counting
  ///   loop with constant bounds
  /// \param finding: the finding, with finding.work set
  void gate(
    const function_contextt &context,
    const loop_contextt &loop,
    const std::optional<mp_integer> &constant_trip_count,
    perf_findingt &finding);

  /// The number of functions analysed by the loop bound analysis and the
  /// time it took.
  std::size_t bound_functions = 0;
  double bound_seconds = 0;

private:
  const goto_modelt &goto_model;
  const namespacet &ns;
  const perf_gating_optionst options;
  message_handlert &message_handler;
  perf_input_analysist input;
  std::unique_ptr<loop_bound_analysist> bounds;
  std::set<irep_idt> bounded_functions;
  /// Trip counts by function and loop header.
  std::map<std::pair<irep_idt, unsigned>, perf_quantityt> trip_counts;

  perf_quantityt trip_count(
    const function_contextt &context,
    const loop_contextt &loop,
    const std::optional<mp_integer> &constant_trip_count);
  std::optional<perf_quantityt>
  loop_bound_size(const function_contextt &context, const loop_contextt &loop);
  perf_quantityt
  exit_size(const function_contextt &context, const loop_contextt &loop);
  /// \return what the exit of \p loop when \p condition holds depends
  ///   on: the bound that a counter or cursor is compared with, the end of
  ///   a sequence of results of a call, or the object a cursor walks (the
  ///   unknown evidence says why there is none); \p small_sequence is set
  ///   if the exit is the end of a sequence of results that depends only on
  ///   the command line (the options that getopt returns), not if it
  ///   depends only on constants
  perf_provenancet exit_provenance(
    const function_contextt &context,
    const loop_contextt &loop,
    const exprt &condition,
    bool &small_sequence);
  perf_quantityt work_size(
    const function_contextt &context,
    const loop_contextt &loop,
    const perf_findingt &finding);
  std::optional<perf_quantityt> callee_bound_size(
    const function_contextt &context,
    goto_programt::const_targett call);
  /// Classify \p bound, with the symbols \p symbols, in \p function; with
  /// \p call, the bound is in terms of the callee's parameters, which are
  /// replaced by the call's arguments.
  perf_quantityt classify_bound(
    const irep_idt &function,
    const bound_exprt &bound,
    const std::map<irep_idt, bound_symbolt> &symbols,
    std::optional<goto_programt::const_targett> call,
    const irep_idt &caller);
  perf_provenancet substitute(
    const perf_provenancet &callee_provenance,
    goto_programt::const_targett call,
    const irep_idt &caller);
  loop_bound_analysist &bound_analysis();
  /// \return why the loop bound analysis is not run on \p function, if
  ///   it is not (too large, or the time budget of the model is used up)
  std::optional<std::string> skip_bounds(const irep_idt &function) const;
  /// Count the loop bound analysis of \p function, started at \p start.
  void record_bound_time(
    const irep_idt &function,
    std::chrono::steady_clock::time_point start);
  /// \return the size in bytes (with the terminator) of the longest string
  ///   literal that the calls of \p function in the model pass as its
  ///   parameter \p index, also through parameters of the calling
  ///   functions (up to \p depth levels); nothing if a call passes
  ///   something else, if there is no call, or if the address of a function
  ///   on the way is taken (it may be called through a pointer)
  std::optional<mp_integer> literal_arguments(
    const irep_idt &function,
    std::size_t index,
    std::size_t depth);
  /// The direct calls of each function with a body, by caller, and the
  /// functions whose address is taken (computed on first use).
  std::map<
    irep_idt,
    std::vector<std::pair<irep_idt, goto_programt::const_targett>>>
    call_sites;
  std::set<irep_idt> address_taken;
  bool call_sites_done = false;
  /// \return the fixed size in bytes of the object \p pointer points to at
  ///   \p t, if it is an array (or a string literal) of known size
  std::optional<mp_integer> fixed_object_size(
    const function_contextt &context,
    goto_programt::const_targett t,
    const exprt &pointer) const;
};

/// \return \p provenance as a quantity, described by \p text
perf_quantityt
perf_quantity_of(const perf_provenancet &provenance, const std::string &text);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_GATING_H
