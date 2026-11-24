/*******************************************************************\

Module: Performance findings: loop footprints and detectors

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: loop footprints and the detectors for F1, F2 and
/// F4, which match a pattern in a loop and then check its side conditions
/// against the loop's footprint. The detectors of each class are defined in
/// perf_detect_f1.cpp, perf_detect_f2.cpp and perf_detect_f4.cpp.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_DETECTOR_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_DETECTOR_H

#include <util/mp_arith.h>

#include <analyses/natural_loops.h>

#include "perf_findings.h"
#include "perf_function_context.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class message_handlert;
class optionst;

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
  void detect_f2(const loop_contextt &loop, goto_programt::const_targett call);
  void detect_f4(const loop_contextt &loop, goto_programt::const_targett call);
  void detect_f4_appender(
    const loop_contextt &loop,
    goto_programt::const_targett call);
  void detect_f4_realloc(
    const loop_contextt &loop,
    goto_programt::const_targett call,
    const perf_accumulatort &accumulator);
};

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_DETECTOR_H
