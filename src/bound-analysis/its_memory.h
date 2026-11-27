/*******************************************************************\

Module: Memory abstraction of the GOTO-to-ITS translation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The memory abstraction of the GOTO-to-ITS translation (goto_to_its.h):
/// which memory a pointer may point into, which memory an instruction or
/// a call may write, and whether a write may modify a memory location that
/// the translation tracks as an ITS variable.
///
/// Abstract objects (its_object_roott) are the objects of variables, the
/// objects allocated at one instruction, the objects that pointer
/// parameters point to at function entry, errno, read-only objects (string
/// literals, functions), and UNKNOWN, which stands for every object that a
/// pointer read from memory or returned by a call may point to.
///
/// its_points_tot is a flow-insensitive analysis of one function. It maps
/// every pointer-typed variable that is not of static lifetime to the
/// roots of the values assigned to it, and computes which local objects
/// escape: their address is stored to memory, passed to a call that may
/// keep it, returned, or converted to an integer. Two roots may denote the
/// same object (may_alias) if they are equal, or if one is UNKNOWN or a
/// PARAMETER and the other is an object that existed before the function
/// was entered and can be reached by other code: an escaped object, a
/// variable of static lifetime with external linkage or whose address is
/// taken anywhere in the model, another PARAMETER, or UNKNOWN. A PARAMETER
/// never aliases an object created by the function. Under the optimistic
/// NO_ALIAS assumption (its_assumptiont), distinct PARAMETERs and
/// PARAMETER and UNKNOWN do not alias.
///
/// The analysis is sound for executions without undefined behaviour in
/// pointer operations (its_assumptiont::kindt::VALID_POINTER): a pointer
/// derived from a pointer to an object by arithmetic points into the same
/// object.
///
/// its_write_summariest computes, for every function with a body, what it
/// may write as seen by its callers (its_write_summaryt), by a fixpoint
/// over the call graph. Calls of functions without body use the library
/// table of its_library.h, or are assumed to write anything reachable.

#ifndef CPROVER_BOUND_ANALYSIS_ITS_MEMORY_H
#define CPROVER_BOUND_ANALYSIS_ITS_MEMORY_H

#include <util/expr.h>
#include <util/irep.h>
#include <util/mp_arith.h>

#include <goto-programs/goto_functions.h>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class namespacet;
class symbol_tablet;

/// An abstract object that a pointer may point into.
struct its_object_roott
{
  enum class kindt
  {
    /// The object of a variable (local, parameter or of static lifetime)
    SYMBOL,
    /// The objects allocated by one instruction of the function
    HEAP,
    /// The object that a pointer parameter points to at function entry
    PARAMETER,
    /// The errno object, reached through `__errno_location`
    ERRNO,
    /// String literals and functions, which are never written
    READ_ONLY,
    /// Any object that a pointer read from memory, returned by a call, or
    /// converted from an integer may point to
    UNKNOWN
  };

  kindt kind = kindt::UNKNOWN;
  /// SYMBOL, PARAMETER: the identifier of the variable
  irep_idt identifier;
  /// HEAP: the location number of the allocating instruction
  unsigned site = 0;

  static its_object_roott unknown()
  {
    return its_object_roott{};
  }

  bool operator<(const its_object_roott &other) const;
  bool operator==(const its_object_roott &other) const;

  std::string to_string() const;
};

using its_rootst = std::set<its_object_roott>;

/// An lvalue split into its root (a variable, or the object a pointer
/// points to) and the member and index steps within the root.
struct its_lvalue_patht
{
  struct stept
  {
    /// The component of a member step; empty for an index step
    irep_idt component;
    /// The index of an index step; nil for a member step
    exprt index;
    /// The type of the aggregate the step selects from
    typet aggregate_type;
  };

  /// True if the root is the object a pointer points to
  bool through_pointer = false;
  /// The variable (a symbol_exprt) or the pointer to the root object
  exprt root;
  std::vector<stept> steps;
  /// The type of the lvalue
  typet type;
};

/// Splits \p lvalue into root and steps.
/// \return the decomposition, or an empty optional if \p lvalue has another
///   form (for instance byte updates or conditional lvalues)
std::optional<its_lvalue_patht>
its_decompose_lvalue(const exprt &lvalue, const namespacet &ns);

/// Splits a pointer into a base pointer and a constant offset in bits, by
/// removing pointer typecasts and additions of constants.
/// \return the base, and the offset if it is constant
std::pair<exprt, std::optional<mp_integer>>
its_pointer_base(const exprt &pointer, const namespacet &ns);

/// Normalises an lvalue so that equal locations have equal expressions:
/// index expressions and constant pointer offsets are simplified,
/// `*(p + 0)` becomes `*p`, and a typecast around the lvalue (which the C
/// front end produces for assignments to bit-fields) is removed.
exprt its_normalise_lvalue(const exprt &lvalue, const namespacet &ns);

/// A write to memory, as seen by the function performing it.
struct its_memory_writet
{
  enum class kindt
  {
    /// The lvalue `lvalue` is written
    LVALUE,
    /// Any part of the object that the pointer `lvalue` points into
    OBJECT,
    /// Any part of any object with a root in `roots`
    ROOTS,
    /// FILE objects (its_library_effectst::writes_streams)
    STREAMS
  };

  kindt kind = kindt::ROOTS;
  exprt lvalue;
  its_rootst roots;
  /// What performs the write, for diagnostics
  std::string description;
  /// True if the write stores an output of the environment: errno, and
  /// the globals that a library function documents as its outputs (such as
  /// optarg and optind for getopt)
  bool environment = false;
};

/// The memory that a function may write as seen by its callers.
struct its_write_summaryt
{
  /// Writes through pointers of unknown origin (anywhere in UNKNOWN)
  bool unknown = false;
  /// Writes errno
  bool writes_errno = false;
  /// Writes FILE objects
  bool writes_streams = false;
  /// Variables written (anywhere in the variable) that callers may see:
  /// those of static lifetime, and locals that the function does not
  /// declare itself (the variables of the enclosing function that a GCC
  /// nested function accesses)
  std::set<irep_idt> globals;
  /// Per parameter index, lvalues of the form `p->f` (rooted at the
  /// object the parameter p points to at entry, which the function never
  /// reassigns) that may be written
  std::map<std::size_t, std::set<exprt>> parameter_lvalues;
  /// Parameter indices into whose objects the function may write anywhere
  std::set<std::size_t> parameter_objects;

  bool operator==(const its_write_summaryt &other) const;
  bool operator!=(const its_write_summaryt &other) const
  {
    return !(*this == other);
  }
};

/// Model-wide facts used by the memory abstraction.
struct its_model_factst
{
  /// Variables whose address is taken anywhere in the model (code and
  /// static initialisers)
  std::set<irep_idt> address_taken;
};

/// \return the facts of \p functions and \p symbol_table
its_model_factst its_compute_model_facts(
  const goto_functionst &functions,
  const symbol_tablet &symbol_table);

class its_write_summariest;

/// Flow-insensitive points-to analysis of one function; see the file
/// documentation.
class its_points_tot
{
public:
  /// \param function: the function to analyse
  /// \param parameters: its parameter identifiers
  /// \param functions: all functions of the model, to look up callees
  /// \param ns: the namespace
  /// \param facts: model-wide facts
  /// \param no_alias: whether the NO_ALIAS assumption is made
  its_points_tot(
    const goto_programt &function,
    const std::vector<irep_idt> &parameters,
    const goto_functionst &functions,
    const namespacet &ns,
    const its_model_factst &facts,
    bool no_alias);

  /// \param pointer: a pointer-typed expression
  /// \return the roots of the objects \p pointer may point into; empty for
  ///   a null pointer
  its_rootst roots(const exprt &pointer) const;

  /// \return whether \p a and \p b may denote the same object
  bool may_alias(const its_object_roott &a, const its_object_roott &b) const;

  /// \return whether some root of \p a may alias some root of \p b
  bool may_alias(const its_rootst &a, const its_rootst &b) const;

  /// \return whether the pointer-typed variable \p identifier is assigned
  ///   anywhere in the function (parameters included)
  bool is_assigned(const irep_idt &identifier) const
  {
    return assigned.count(identifier) != 0;
  }

  /// \return whether \p root escapes
  bool escapes(const its_object_roott &root) const
  {
    return escaped.count(root) != 0;
  }

  /// The roots of the value returned by the call \p call.
  its_rootst call_result_roots(goto_programt::const_targett call) const;

  bool no_alias_assumption() const
  {
    return no_alias;
  }

private:
  const goto_functionst &functions;
  const namespacet &ns;
  const its_model_factst &facts;
  const bool no_alias;
  std::map<irep_idt, its_rootst> symbol_roots;
  std::set<irep_idt> assigned;
  std::set<its_object_roott> escaped;
  std::set<irep_idt> parameter_set;

  its_rootst address_roots(const exprt &object) const;
  bool is_tracked_pointer_symbol(const exprt &expr) const;
  void escape(const exprt &expr, bool safe);
  void mark_escaping(const its_rootst &roots);
  bool exposed_to_unknown(const its_object_roott &root) const;
};

/// Calls \p f for every write that \p instruction performs, as seen by
/// the function containing it: the assigned lvalue of an assignment or of
/// a call, the effects of the callee of a call (from \p summaries, the
/// library table, or unknown), and the writes of OTHER statements.
/// \param instruction: the instruction
/// \param points_to: the points-to analysis of the function containing it
/// \param summaries: the summaries of the functions with body, or nullptr
///   to treat all calls of functions with body as unknown
/// \param functions: all functions of the model
/// \param ns: the namespace
/// \param f: called for each write
void its_instruction_writes(
  const goto_programt::instructiont &instruction,
  const its_points_tot &points_to,
  const its_write_summariest *summaries,
  const goto_functionst &functions,
  const namespacet &ns,
  const std::function<void(const its_memory_writet &)> &f);

/// \return whether \p write may modify the location \p location (an
///   lvalue whose decomposition is \p path); both are interpreted in the
///   same program state
/// \param write: the write
/// \param location: the location, normalised (its_normalise_lvalue)
/// \param path: the decomposition of \p location
/// \param points_to: the points-to analysis of the function
/// \param ns: the namespace
bool its_may_modify(
  const its_memory_writet &write,
  const exprt &location,
  const its_lvalue_patht &path,
  const its_points_tot &points_to,
  const namespacet &ns);

/// The write summaries of all functions with a body; see the file
/// documentation.
class its_write_summariest
{
public:
  its_write_summariest(
    const goto_functionst &functions,
    const namespacet &ns,
    const its_model_factst &facts);

  /// \return the summary of \p function, or nullptr if it has no body
  const its_write_summaryt *find(const irep_idt &function) const;

  /// The variables of static lifetime that the functions of the model
  /// that code outside the model may call (functions with external linkage
  /// or whose address is taken) may write. A call of an unknown function
  /// may write them, as it may call back into the model.
  const std::set<irep_idt> &callback_globals() const
  {
    return callback_globals_set;
  }

private:
  std::map<irep_idt, its_write_summaryt> summaries;
  std::set<irep_idt> callback_globals_set;
};

#endif // CPROVER_BOUND_ANALYSIS_ITS_MEMORY_H
