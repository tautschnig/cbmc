/*******************************************************************\

Module: Performance findings: per-function alias information

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: per-function alias information, access paths and
/// effects of writes and calls, shared by the summaries and the detectors.
///
/// Aliasing: local_may_aliast treats the initial values of distinct pointer
/// parameters (and global pointers) as distinct objects. To be conservative,
/// this analysis also considers two pointers may-aliased if both may point
/// to such "foreign" objects. A write through a pointer that
/// local_may_aliast cannot resolve may modify anything (as in CARAMEL-C),
/// unless it writes a member of a struct type whose address is not taken:
/// such writes are described by the member (see perf_path.h).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_CONTEXT_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_CONTEXT_H

#include <analyses/local_may_alias.h>

#include "perf_function_pointers.h"
#include "perf_summary.h"

#include <map>
#include <optional>
#include <set>
#include <string>

class namespacet;

/// What a pointer may point to, as derived from local_may_aliast.
struct pointer_targetst
{
  /// May point anywhere.
  bool unknown = false;
  /// May point to an object that existed when the function was entered
  /// (the initial value of a parameter or global pointer, or a global).
  bool foreign = false;
  /// May point to memory allocated in this function.
  bool heap = false;
  /// Parameters (indices) whose initial value it may equal.
  std::set<std::size_t> parameters;
  /// Variables (local or global) whose address it may be.
  std::set<irep_idt> objects;
  /// Global pointer variables whose (initial) value it may have.
  std::set<irep_idt> global_pointers;
  /// May point to a string literal.
  bool string_literal = false;
};

/// Per-function context: alias information and helpers shared by the
/// summaries and the detectors.
class function_contextt
{
public:
  /// \param function_id: the name of the function
  /// \param goto_function: its body
  /// \param ns: the namespace of the model
  /// \param summaries: the summaries of the functions it may call
  /// \param type_facts: field facts of the model
  function_contextt(
    const irep_idt &function_id,
    const goto_functiont &goto_function,
    const namespacet &ns,
    const summariest &summaries,
    const perf_type_factst &type_facts);

  const irep_idt function_id;
  const goto_functiont &goto_function;
  const namespacet &ns;
  const summariest &summaries;
  const perf_type_factst &type_facts;
  local_may_aliast local_may_alias;
  std::map<irep_idt, std::size_t> parameter_index;
  /// For each parameter, the kind of Rust reference it is, if the model
  /// records it (`#rust_reference` of the code type's parameter, written by
  /// a Kani patched to record it): `shared`, `shared_interior` or `mut`;
  /// empty for other parameters and models.
  std::vector<irep_idt> rust_references;
  /// Local pointers assigned the result of a call. local_may_aliast
  /// represents such a value by the variable alone, without any object.
  std::set<irep_idt> opaque_pointers;
  /// The instructions that assign each symbol as a whole.
  std::map<irep_idt, std::vector<goto_programt::const_targett>> definitions;
  /// Global variables that some function of the model assigns or takes the
  /// address of; nullptr means all.
  const std::set<irep_idt> *modified_globals = nullptr;
  /// The candidates of calls through function pointers; nullptr means that
  /// such calls are not resolved.
  const perf_function_pointerst *function_pointers = nullptr;

  /// \return the index of the Rust reference parameter (rust_references)
  ///   that \p pointer is, or points into (`&(*p).x`, `&(*p)[i]`), if the
  ///   function never assigns the parameter nor takes its address
  std::optional<std::size_t> reference_parameter(const exprt &pointer) const;
  /// \return true if parameters \p i and \p j are two distinct Rust
  ///   reference parameters of which at least one is `&mut`: their
  ///   referents do not overlap
  bool distinct_references(std::size_t i, std::size_t j) const;

  /// \param identifier: a global pointer variable
  /// \param limit: a size in bytes
  /// \return true if global pointer \p identifier always points to a string
  ///   literal of at most \p limit bytes: it is initialised to one, and no
  ///   function of the model assigns it or takes its address
  bool
  is_short_literal_pointer(const irep_idt &identifier, std::size_t limit) const;

  /// \param identifier: a symbol
  /// \return true if \p identifier is not a local variable of the function
  bool is_global(const irep_idt &identifier) const
  {
    return !local_may_alias.locals.is_local(identifier);
  }

  /// \param identifier: a symbol
  /// \return true if \p identifier is a variable of static lifetime that
  ///   summaries may name as the root of a path (perf_patht::roott::GLOBAL):
  ///   not a local or parameter of the function, and not one of CBMC's own
  ///   (`__CPROVER_...`) variables
  bool is_global_root(const irep_idt &identifier) const;

  /// \param identifier: a symbol
  /// \return true if the address of \p identifier is taken
  bool is_dirty(const irep_idt &identifier) const
  {
    return local_may_alias.dirty(identifier);
  }

  /// \param expr: an expression of the function
  /// \return \p expr as C source text
  std::string to_string(const exprt &expr) const;

  /// \param callee: the called function, or empty for an unresolved
  ///   function pointer
  /// \return the effects of calling \p callee: from the library tables, else
  ///   from the summary of its body, else unknown
  perf_effectst call_effects(const irep_idt &callee) const;

  /// \param call: a call instruction of the function
  /// \return the functions \p call may call: the callee, or the candidates
  ///   of a call through a function pointer; empty if not known
  std::vector<irep_idt> call_targets(goto_programt::const_targett call) const;

  /// \param call: a call instruction of the function
  /// \param limit: the largest number of candidates of a call through a
  ///   function pointer
  /// \return as call_targets, with up to \p limit candidates
  std::vector<irep_idt>
  call_targets(goto_programt::const_targett call, std::size_t limit) const;

  /// \param call: a call instruction of the function
  /// \return the effects of \p call: those of its callee, or the join of
  ///   the effects of the candidates of a call through a function pointer
  perf_effectst call_effects(goto_programt::const_targett call) const;

  /// \param callee: the called function
  /// \return the traversal summary of \p callee if it is a read-only
  ///   traversal, or nullptr
  const perf_traversalt *call_traversal(const irep_idt &callee) const;

  /// \param callee: the called function
  /// \return what \p callee accumulates: from the library tables, or if it
  ///   is a wrapper of such a function; nullptr otherwise
  const perf_accumulatort *call_accumulator(const irep_idt &callee) const;

  /// \param callee: the called function
  /// \return the summary of \p callee's body (computed, or from a summary
  ///   file), or nullptr
  const function_summaryt *body_summary(const irep_idt &callee) const
  {
    const auto summary = summaries.find(callee);
    return summary == summaries.end() ? nullptr : &summary->second;
  }

  /// \param t: an instruction of the function
  /// \param pointer: a pointer-typed expression
  /// \return what \p pointer may point to before \p t
  pointer_targetst
  targets(goto_programt::const_targett t, const exprt &pointer) const;

  /// Conservative may-alias: local_may_aliast, plus "both may point to
  /// objects that existed on function entry".
  /// \param t: an instruction of the function
  /// \param a: a pointer-typed expression
  /// \param b: a pointer-typed expression
  /// \return true if \p a and \p b may point to the same object before \p t
  bool may_alias(goto_programt::const_targett t, const exprt &a, const exprt &b)
    const;

  /// For functions converted from JVM bytecode: true if \p a and \p b are
  /// references that cannot be the same object, because one is a local that
  /// only holds objects allocated at one site of this function and the other
  /// is a parameter that the function does not assign, or a local that only
  /// holds objects allocated at another site. (Java passes references by
  /// value: a callee cannot make a parameter refer to the caller's new
  /// object.)
  bool distinct_jvm_objects(const exprt &a, const exprt &b) const;

  /// True if the function was converted from JVM bytecode.
  bool jvm = false;

  /// \param t: an instruction of the function
  /// \param pointer: a pointer-typed expression
  /// \return the effect of an untyped write through \p pointer (one that
  ///   may write any byte of the object), in terms of the caller
  perf_effectst
  write_effect(goto_programt::const_targett t, const exprt &pointer) const;

  /// \param t: an instruction of the function
  /// \param lhs: an lvalue
  /// \return the effect of assigning to \p lhs, in terms of the caller
  perf_effectst
  lhs_effect(goto_programt::const_targett t, const exprt &lhs) const;

  /// \param lhs: an lvalue
  /// \return the member that \p lhs writes, if it writes one member of a
  ///   struct type whose address is not taken (only such writes can be
  ///   described by the member alone)
  std::optional<perf_fieldt> typed_member(const exprt &lhs) const;

  /// \param pointer: a pointer-typed expression of the function
  /// \param locals: allow paths rooted at local variables (as the objects
  ///   they point to, or the variables themselves)
  /// \param at: if given, the instruction where \p pointer is evaluated
  /// \return the path of the object \p pointer points to, if it can be
  ///   named: parameters must not be assigned in the function (or, if \p at
  ///   is given, before \p at), and local variables are looked through if
  ///   they have a single definition
  std::optional<perf_patht> value_path(
    const exprt &pointer,
    bool locals = false,
    std::optional<goto_programt::const_targett> at = {}) const;

  /// \param lvalue: an lvalue of the function
  /// \param locals: as for value_path
  /// \return the path of \p lvalue, if it can be named
  std::optional<perf_patht>
  lvalue_path(const exprt &lvalue, bool locals = false) const;

  /// \param identifier: a local variable
  /// \return its single definition, if it has exactly one and it is an
  ///   assignment (not a call) and its address is not taken
  std::optional<goto_programt::const_targett>
  single_definition(const irep_idt &identifier) const;

private:
  /// Add to \p result what local \p identifier, which is assigned the
  /// results of calls, may point to: fresh memory for allocators, the block
  /// reallocated for realloc-like functions, else anything.
  void call_result_targets(const irep_idt &identifier, pointer_targetst &result)
    const;
  /// The locals call_result_targets is resolving (to stop at cycles).
  mutable std::set<irep_idt> resolving;

  std::optional<perf_patht> value_path(
    const exprt &pointer,
    bool locals,
    std::optional<goto_programt::const_targett> at,
    std::size_t depth) const;
  /// \return true if no assignment to \p identifier reaches \p at
  bool unassigned_before(
    const irep_idt &identifier,
    goto_programt::const_targett at) const;
  /// For unassigned_before: the location numbers of the instructions that
  /// an assignment to each symbol reaches.
  mutable std::map<irep_idt, std::set<unsigned>> reached_by_assignment;
  std::optional<perf_patht> lvalue_path(
    const exprt &lvalue,
    bool locals,
    std::optional<goto_programt::const_targett> at,
    std::size_t depth) const;
};

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_CONTEXT_H
