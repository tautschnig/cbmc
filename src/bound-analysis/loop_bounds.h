/*******************************************************************\

Module: Loop bounds of GOTO functions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Symbolic loop bounds of GOTO functions: the end-to-end pipeline of the
/// difference-constraint bound analysis of Sinn, "Automated Complexity
/// Analysis for Imperative Programs", PhD thesis, TU Wien, 2016 ([T];
/// loopus-spec Sect. 2.1):
///
/// 1. inline loop-free callees (its_inline_callees) and translate the
///    function into an integer transition system with large-block encoding
///    (goto_to_its);
/// 2. contextualize the ITS (contextualize; [T] Sect. 4.1.3) and abstract
///    it into a difference constraint program (its_to_dcp);
/// 3. rename variables to obtain a reset DAG (rename_variables);
/// 4. infer local bound (set) mappings (find_local_bounds) and run the bound
///    algorithm of [T] Defs. 27 and 31, with integer division
///    ([T] Sect. 4.2.3); every transition gets the minimum of both bounds
///    (both are sound, and neither is always more precise; loopus-spec
///    Q25).
///
/// A loop's bound is the sum of the transition bounds of its back edges
/// (the transitions that enter the loop header from inside the loop), i.e.,
/// the number of iterations over one call of the function, expressed over
/// the values of parameters and globals at function entry. The cost of a
/// function under the back-edge cost model is the sum over all back edges
/// ([T] Sect. 5.1).
///
/// The path-sensitive algorithms of [T] Defs. 40 and 42 are further
/// variants; they need path-sensitive local bounds and do not use joint
/// bounds.
///
/// Runs (loopus-spec Q24): by default bounds hold for all runs, including
/// runs that end in exit(), abort() or an infinite loop elsewhere, and
/// prefixes of runs; local bound sets found by step 3 of [T] Sect. 3.6 then
/// contain the constant 1, and the path-sensitive variants, which [T]
/// proves sound for complete runs only, are applied to the DCP extended by
/// a transition without constraints from every location to the exit. With
/// loop_bound_optionst::complete_runs_only, bounds hold only for runs that
/// return from the function.
///
/// Assumptions: the ITS is a sound abstraction of the bit-vector program
/// only on runs on which its side conditions hold (no arithmetic overflow,
/// no lossy conversion) and on which its memory assumptions hold (pointer
/// validity: every pointer that is dereferenced points into a live object
/// and the access is within its bounds, and pointers that are compared or
/// subtracted point into the same object; see its_assumptiont). Each bound
/// lists the side conditions and memory assumptions of the transitions
/// that can reach the loop; CBMC's --signed-overflow-check,
/// --unsigned-overflow-check, --conversion-check, --pointer-check and
/// --pointer-primitive-check can discharge them. The premises that the
/// translation does not record per transition also apply: pointer
/// arithmetic stays within its object, callees that are not inlined access
/// memory validly (their write summaries rely on it), and functions without
/// a body have the memory effects that its_library.h describes. No
/// optimistic assumption in the sense of [T] Sect. 5.1.1 is made unless
/// requested by goto_to_its_optionst::assume_no_alias (loopus's "pointers
/// do not alias") or goto_to_its_optionst::assume_strict_aliasing; each use
/// is then listed with the bound. Values that the ITS cannot represent
/// (memory that is not tracked, results of calls) are non-deterministic.
///
/// Per-entry bounds: optionally, each loop is also analysed on its own,
/// from an arbitrary state at its header. The resulting bound is the number
/// of iterations per entry of the loop, over the values of all variables
/// when the loop is entered ([T] p. 111 mentions such an option of loopus).
/// It exists for loops whose counters start from values the ITS cannot
/// express in terms of the function's inputs.

#ifndef CPROVER_BOUND_ANALYSIS_LOOP_BOUNDS_H
#define CPROVER_BOUND_ANALYSIS_LOOP_BOUNDS_H

#include <util/expr.h>
#include <util/source_location.h>

#include <goto-programs/goto_model.h>

#include "bound_expr.h"
#include "goto_to_its.h"
#include "its_to_dcp.h"

#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class json_objectt;
class message_handlert;

/// Options of loop_bound_analysist.
struct loop_bound_optionst
{
  /// Options of the translation into an ITS
  goto_to_its_optionst its;
  /// Inline loop-free callees with at most this many instructions; 0
  /// disables inlining
  std::size_t inline_limit = 64;
  /// If positive, the limit of the inlining of callees: a call is not
  /// inlined if the function's body and the callee have more instructions
  /// than this together, and no further nesting level is inlined once that
  /// happens (its_inline_callees). The function is then analysed with the
  /// calls that were not inlined. Without a limit, the inlined body can
  /// be many times the original, and so the translation's cost: a Rust
  /// `quote!` expansion of 1,022 instructions grew to 88,538, and virtual
  /// calls of a JVM model resolved to up to 16 implementations grow the
  /// body exponentially in the nesting depth (48 GB for
  /// commons-collections4 4.0). goto-instrument:
  /// --loop-bounds-max-instructions; goto-analyzer --perf-findings and the
  /// critical-section census use the default.
  std::size_t max_instructions = 8192;
  /// Options of the abstraction into a DCP
  its_to_dcp_optionst abstraction;
  /// Bound complete runs only (runs that return from the function), see the
  /// file documentation; loopus-spec Q24
  bool complete_runs_only = false;
  /// Whether to use the path-sensitive variants
  bool path_sensitive = true;
  /// Whether to contextualize the ITS ([T] Sect. 4.1.3) before abstraction
  bool contextualize = true;
  /// Contextualization is skipped if it would yield more transitions
  std::size_t max_contextualized_transitions = 1000;
  /// Maximum number of simple paths the path-sensitive variants enumerate
  std::size_t max_paths = 2000;
  /// Maximum size of a local bound set ([T] Sect. 4.2.1: 3 suffices in
  /// practice)
  std::size_t max_local_bound_set = 3;
  /// Whether to compute per-entry bounds of every loop
  bool per_entry_bounds = true;
  /// ITSs with more transitions are not analysed; their bounds are unknown
  std::size_t max_transitions = 2000;
  /// If positive, the contextualized variant and the per-entry analyses are
  /// skipped once the analysis of a function has taken this long
  double time_budget_seconds = 0;
  /// If positive, the analysis of a function is abandoned once it has taken
  /// this long (seconds): its loops get no bounds, and
  /// function_boundst::error says why. It is checked after inlining, after
  /// the ITS translation (which itself stops at the smaller of
  /// its.max_seconds and the time left), after each variant of the
  /// abstraction and bound computation, and before each per-entry
  /// analysis; the optional parts also stop at it. The model-wide facts
  /// that the first analysed function computes (the private copy of the
  /// model, the write summaries) count against that function.
  double max_seconds = 0;
  /// Whether to record the DCP, the local bounds and the transition bounds
  /// in function_boundst::dcp (for debugging and tests)
  bool record_dcp = false;
};

/// A symbolic constant occurring in a bound: the clamped value max(e, 0) of
/// a norm e over entry values.
struct bound_symbolt
{
  /// The name used in bound expressions, e.g. `n`, `max(len, 0)` or
  /// `(n + 1)`
  irep_idt name;
  /// The norm e as text, e.g. `len - 1`
  std::string norm;
  /// The norm e as an expression of type integer over the program symbols,
  /// each of which denotes its value at function entry (or, for per-entry
  /// bounds, at loop entry); memory locations are their lvalues (such as
  /// `p->f`), and pointers and addresses are converted to their address.
  /// Nil if the norm mentions a variable that no C expression denotes,
  /// such as a terminator variable `term(p)` (the address of the first
  /// zero element at or after p, see goto_to_its)
  exprt value;
};

/// Symbolic constants by name.
using bound_symbolst = std::map<irep_idt, bound_symbolt>;

/// An assumption under which a bound holds.
struct bound_assumptiont
{
  enum class kindt
  {
    /// A side condition of the ITS (no overflow, no lossy conversion)
    SIDE_CONDITION,
    /// A memory assumption of the ITS (its_assumptiont): pointer validity,
    /// and the optimistic strict-aliasing and no-alias assumptions if the
    /// translation was asked to make them
    MEMORY,
    /// The bound holds only for runs that return from the function
    COMPLETE_RUNS
  };

  kindt kind = kindt::SIDE_CONDITION;
  /// The kind of side condition or memory assumption, e.g. "signed
  /// overflow" or "valid pointer"
  std::string category;
  /// The condition over the pre-state of the transition and the operation,
  /// e.g. `i <= 2147483646 (signed overflow in i + 1 (signed 32 bit) at
  /// main.c:7)`
  std::string description;
  source_locationt source_location;
  /// The GOTO instruction of the operation, if known
  std::optional<unsigned> goto_location_number;

  bool operator<(const bound_assumptiont &other) const;
};

/// The bound of one loop.
struct loop_boundt
{
  irep_idt function;
  /// The ids (goto_programt::loop_id) of the backward jumps to the header
  std::vector<irep_idt> loop_ids;
  /// The source location of the loop header
  source_locationt source_location;
  /// The position of the header instruction in the body of the function
  /// as passed to loop_bound_analysist (before inlining)
  std::size_t header_index = 0;
  /// Number of iterations (executions of back edges) over one call of the
  /// function, over the symbolic constants of function_boundst::symbols;
  /// infinity if no bound was found
  bound_exprt bound = bound_exprt::infinity();
  /// Number of iterations per entry of the loop, over per_entry_symbols,
  /// if computed; infinity if no bound was found
  std::optional<bound_exprt> per_entry_bound;
  /// The symbolic constants that occur in per_entry_bound (values at loop
  /// entry)
  bound_symbolst per_entry_symbols;
  /// The DCP of the per-entry analysis, if loop_bound_optionst::record_dcp
  /// is set
  std::string per_entry_dcp;
  /// The assumptions under which `bound` holds
  std::vector<bound_assumptiont> assumptions;
  /// Why no bound was found, if so
  std::string reason;
  /// The ITS translation of the loop's transitions loses no precision
  bool exact = true;
  /// Kinds of precision loss in the transitions of the loop and those that
  /// reach it, with counts
  std::map<std::string, std::size_t> losses;
  /// The precision losses in what the loop's own control depends on
  /// (itst::loop_control_losses); empty if the loop is control exact
  std::vector<its_reasont> control_losses;

  bool is_bounded() const
  {
    return !bound.is_infinity();
  }
};

/// Statistics of the analysis of one function.
struct function_bound_statisticst
{
  std::size_t its_locations = 0;
  std::size_t its_transitions = 0;
  std::size_t norms = 0;
  std::size_t dcp_variables = 0;
  std::size_t dcp_constraints = 0;
  std::size_t solver_queries = 0;
  std::size_t sat_calls = 0;
  bool stratifiable = true;
  /// Wall-clock time of translation, abstraction and bound computation
  double seconds = 0;
  double its_seconds = 0;
  double abstraction_seconds = 0;
  double bound_seconds = 0;
};

/// The loop bounds of one function.
struct function_boundst
{
  irep_idt function;
  /// Why the function was not analysed (e.g. irreducible control flow);
  /// empty if it was
  std::string error;
  std::vector<loop_boundt> loops;
  /// Sum of the bounds of all back edges (the back-edge cost model)
  bound_exprt cost;
  /// The assumptions under which `cost` holds
  std::vector<bound_assumptiont> assumptions;
  /// The symbolic constants that occur in the bounds
  bound_symbolst symbols;
  function_bound_statisticst statistics;
  /// The DCP, local bounds and transition bounds, if
  /// loop_bound_optionst::record_dcp is set
  std::string dcp;
};

/// Computes and caches loop bounds of the functions of a GOTO model, see
/// the file documentation. The model passed to the constructor is not
/// modified; inlining works on a private copy, made on first use. The
/// model must outlive this object and must not be changed while it is
/// used.
///
/// Example: the trip count of a loop whose header is `target` in the body
/// of function `f`:
/// \code
/// loop_bound_analysist analysis{goto_model, {}, message_handler};
/// const loop_boundt *loop = analysis.loop_bound("f", target);
/// if(loop != nullptr && loop->is_bounded())
///   log.status() << "at most " << loop->bound << " iterations, "
///                << complexity_class(loop->bound) << messaget::eom;
/// \endcode
class loop_bound_analysist
{
public:
  loop_bound_analysist(
    const goto_modelt &goto_model,
    loop_bound_optionst options,
    message_handlert &message_handler);

  ~loop_bound_analysist();

  /// \return the loop bounds of \p function (which must have a body),
  ///   computed on first request
  const function_boundst &analyse(const irep_idt &function);

  /// The bound of the loop with header \p loop_header.
  /// \param function: a function with a body in the model
  /// \param loop_header: an instruction of the body of \p function: the
  ///   loop header (the target of the back edges, as in natural_loopst), or
  ///   a backward jump to it
  /// \return the bound, or nullptr if \p loop_header is not the header of a
  ///   loop or the function could not be analysed
  const loop_boundt *loop_bound(
    const irep_idt &function,
    goto_programt::const_targett loop_header);

  /// Set loop_bound_optionst::max_seconds for the functions analysed from
  /// now on (results already computed are kept): a caller with a time
  /// budget for all functions passes what is left of it.
  void set_max_seconds(double seconds)
  {
    options.max_seconds = seconds;
  }

private:
  const goto_modelt &goto_model;
  loop_bound_optionst options;
  message_handlert &message_handler;
  /// private copy of the model, for inlining
  std::unique_ptr<goto_modelt> working_copy;
  /// the write summaries of all functions of the model, computed on first
  /// use
  std::unique_ptr<its_translation_contextt> context;
  std::map<irep_idt, function_boundst> cache;
};

/// The bound \p bound as an expression of type integer over the program
/// symbols, with the symbolic constants replaced by max(e, 0) of their
/// norms e.
/// \param bound: a bound expression
/// \param symbols: the symbolic constants that may occur in \p bound
/// \return the expression, or an empty optional for infinity and for
///   bounds over a symbol without an expression (see bound_symbolt::value)
std::optional<exprt>
bound_to_expr(const bound_exprt &bound, const bound_symbolst &symbols);

/// Prints the loop bounds of a function in human-readable form.
void output_function_bounds(std::ostream &out, const function_boundst &result);

/// \return the loop bounds of a function in JSON
json_objectt to_json(const function_boundst &result);

#endif // CPROVER_BOUND_ANALYSIS_LOOP_BOUNDS_H
