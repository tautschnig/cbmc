/*******************************************************************\

Module: Translation of GOTO functions into integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Translation of one GOTO function into an integer transition system
/// (design document koat-loat-reimplementation.md, component S2), using
/// large-block encoding (loopus-spec Sect. 2.1 step 3 and Sect. 2.2): the
/// locations are the function entry, the function exit and the loop
/// headers; every transition is a loop-free path between two of them,
/// obtained by symbolic execution of the path.
///
/// Translation of values:
/// - Variables of integer type (signed and unsigned bit-vectors, `_Bool`,
///   `bool`, enumerations) that are parameters, locals, or variables with
///   static lifetime are ITS variables. Their range is the range of their
///   type.
/// - +, -, *, unary minus, integer conversions, shifts by constants,
///   division and remainder by positive constants, and bit-wise and with a
///   mask 2^k - 1 are translated exactly over the mathematical integers.
///   Division, remainder and shifts use auxiliary temporaries with linear
///   constraints. Arithmetic operations on bit-vector types additionally
///   yield side conditions (the result is in the range of the type) unless
///   these follow from the path condition so far and the type ranges of the
///   variables.
/// - Comparisons and the Boolean connectives are translated into
///   disjunctive normal form; `!=` and the conditional operator split the
///   path.
/// - Memory (unless goto_to_its_optionst::track_memory is off): pointers
///   are ITS variables holding addresses in a flat address space, so that
///   pointer arithmetic, comparisons and differences are exact; the address
///   of a variable is a ghost variable `&x` that is constant while the
///   variable is live. Integer- and pointer-valued memory locations reached
///   through a fixed access path are ITS variables as well: members and
///   array elements at constant indices of variables (`s.f`, `a[2]`), and
///   locations reached through tracked pointers (`*p`, `p->f`, `p[3]`,
///   `p->q->f`, up to max_dereferences dereferences). Such a variable
///   denotes the location given by the current values of the pointers on
///   its access path: when one of them changes, the variable becomes
///   unknown. A write updates the location it writes, and makes every
///   other tracked variable that it may modify unknown, as decided by the
///   alias analysis of its_memory.h; so does a call that is not inlined,
///   following the write summary of the callee or the library table of
///   its_library.h. Reads and writes through pointers record the
///   assumption that the pointer is valid (its_assumptiont::VALID_POINTER),
///   as do relational comparisons and differences of pointers. For a write
///   through a pointer or at a variable array index, the assumption that it
///   stays within its object concerns every variable (the alias analysis
///   relies on it for all variables that the write leaves unchanged), so
///   slicing keeps it (its_assumptiont::all_variables).
/// - Everything else (values read from untracked memory, floating-point
///   values, other bit-wise operations, return values of calls that were
///   not inlined) becomes a fresh temporary whose reason is recorded. A
///   condition that cannot be translated is dropped, again with a recorded
///   reason.
///
/// Path explosion policy: if more than max_paths paths start at one
/// location, the join points (instructions with more than one predecessor)
/// reachable from that location without passing another location become
/// additional (auxiliary) locations, and the enumeration restarts. If there
/// are no such join points, the paths split within instructions (case
/// splits of conditions and values); then every conditional jump,
/// assumption and assignment reachable in the same way becomes a location,
/// which bounds the number of paths per location by the case limit. Only if
/// that is not possible either, enumeration continues up to
/// 16 * max_paths paths, then the translation fails.
///
/// Entry values: for each parameter and each variable with static lifetime
/// an ENTRY_VALUE ghost variable `x#entry` is set to the value of x on the
/// transitions leaving the entry location and is never changed afterwards
/// (loopus-spec Sect. 6.3 and Q23).
///
/// Irreducible control flow is rejected with an analysis_exceptiont.

#ifndef CPROVER_BOUND_ANALYSIS_GOTO_TO_ITS_H
#define CPROVER_BOUND_ANALYSIS_GOTO_TO_ITS_H

#include <util/irep.h>

#include "its.h"
#include "its_memory.h"

#include <cstddef>

class goto_modelt;
class message_handlert;

/// Options of goto_to_its.
struct goto_to_its_optionst
{
  /// Number of paths starting at one location above which auxiliary
  /// locations are introduced
  std::size_t max_paths = 256;
  /// Maximum number of cases (disjuncts, or alternative values) a single
  /// expression may produce; above it the expression is abstracted
  std::size_t max_cases = 16;
  /// Whether to remove irrelevant variables (itst::remove_irrelevant_variables)
  bool slice = true;
  /// Whether to introduce entry-value ghost variables
  bool entry_values = true;
  /// Whether to track pointers and memory locations reached through fixed
  /// access paths as ITS variables; if not, all memory reads are
  /// temporaries (writes and calls still use the alias analysis)
  bool track_memory = true;
  /// Maximum number of pointer dereferences in a tracked access path
  std::size_t max_dereferences = 2;
  /// Whether to make the optimistic NO_ALIAS assumption
  /// (its_assumptiont::kindt::NO_ALIAS) where it avoids a precision loss
  bool assume_no_alias = false;
  /// Whether to make the optimistic STRICT_ALIASING assumption
  /// (its_assumptiont::kindt::STRICT_ALIASING) where it avoids a precision
  /// loss
  bool assume_strict_aliasing = false;
  /// If positive, the translation of a function is abandoned with an
  /// analysis_exceptiont once its path enumeration has taken longer than
  /// this many seconds (the enumeration can grow exponentially with the
  /// branches before max_paths stops it)
  double max_seconds = 0;
};

/// Analyses of a whole goto model that the translations of its functions
/// share: model-wide facts and the write summaries of all functions. They
/// stay valid when callees are inlined (its_inline_callees), as inlining
/// does not change what a function writes.
class its_translation_contextt
{
public:
  explicit its_translation_contextt(const goto_modelt &goto_model);

  const its_model_factst facts;
  const its_write_summariest summaries;
};

/// Translates the body of \p function in \p goto_model into an ITS.
/// \param goto_model: the model; only read
/// \param function: name of a function with a body; the location numbers of
///   its instructions must be up to date (goto_functionst::update)
/// \param options: translation options
/// \param message_handler: receives warnings
/// \return the ITS; its transitions are merged (see
///   itst::merge_duplicate_transitions), sliced if requested, and carry the
///   range facts of itst::add_range_facts
itst goto_to_its(
  const goto_modelt &goto_model,
  const irep_idt &function,
  const goto_to_its_optionst &options,
  message_handlert &message_handler);

/// As above, with the model-wide analyses \p context, which must have been
/// computed for \p goto_model (before or after inlining).
itst goto_to_its(
  const goto_modelt &goto_model,
  const irep_idt &function,
  const goto_to_its_optionst &options,
  const its_translation_contextt &context,
  message_handlert &message_handler);

/// Inlines the calls in \p function to callees that have a body, contain
/// no loop (no backward goto), have at most \p size_limit instructions, and
/// are not \p function itself. Inlining is repeated for calls exposed by
/// inlining, up to a nesting depth of 8, which also stops recursion, and
/// while the body of \p function has at most \p max_instructions
/// instructions (if positive): a call is not inlined if the body and the
/// callee have more instructions together, and no further nesting level is
/// inlined once that happens (virtual calls resolved to many
/// implementations otherwise grow the body exponentially in the nesting
/// depth). The loop bound analysis passes
/// loop_bound_optionst::max_instructions.
/// \return the number of inlined calls
std::size_t its_inline_callees(
  goto_modelt &goto_model,
  const irep_idt &function,
  std::size_t size_limit,
  std::size_t max_instructions,
  message_handlert &message_handler);

#endif // CPROVER_BOUND_ANALYSIS_GOTO_TO_ITS_H
