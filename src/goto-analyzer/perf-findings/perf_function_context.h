/*******************************************************************\

Module: Performance findings: per-function alias information

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: per-function alias information and effects of
/// writes and calls, shared by the summaries and the detectors.
///
/// Aliasing: local_may_aliast treats the initial values of distinct pointer
/// parameters (and global pointers) as distinct objects. To be conservative,
/// this analysis also considers two pointers may-aliased if both may point
/// to such "foreign" objects. A write through a pointer that
/// local_may_aliast cannot resolve may modify anything (as in CARAMEL-C).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_CONTEXT_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_CONTEXT_H

#include <analyses/local_may_alias.h>

#include "perf_summary.h"

#include <map>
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
  function_contextt(
    const irep_idt &function_id,
    const goto_functiont &goto_function,
    const namespacet &ns,
    const summariest &summaries);

  const irep_idt function_id;
  const goto_functiont &goto_function;
  const namespacet &ns;
  const summariest &summaries;
  local_may_aliast local_may_alias;
  std::map<irep_idt, std::size_t> parameter_index;
  /// Local pointers assigned the result of a call. local_may_aliast
  /// represents such a value by the variable alone, without any object.
  std::set<irep_idt> opaque_pointers;
  /// Global variables that some function of the model assigns or takes the
  /// address of; nullptr means all.
  const std::set<irep_idt> *modified_globals = nullptr;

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

  /// \param callee: the called function
  /// \return the traversal summary of \p callee if it is a read-only
  ///   traversal, or nullptr
  const perf_traversalt *call_traversal(const irep_idt &callee) const;

  /// \param callee: the called function
  /// \return the summary of \p callee's body, or nullptr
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

  /// \param t: an instruction of the function
  /// \param pointer: a pointer-typed expression
  /// \return the effect of a write through \p pointer, in terms of the
  ///   caller
  perf_effectst
  write_effect(goto_programt::const_targett t, const exprt &pointer) const;

  /// \param t: an instruction of the function
  /// \param lhs: an lvalue
  /// \return the effect of assigning to \p lhs, in terms of the caller
  perf_effectst
  lhs_effect(goto_programt::const_targett t, const exprt &lhs) const;
};

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_FUNCTION_CONTEXT_H
