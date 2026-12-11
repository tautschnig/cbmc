/*******************************************************************\

Module: Performance findings: knowledge about library functions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: what library functions traverse, write and
/// accumulate. Used by the summaries and the detectors.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LIBRARY_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LIBRARY_H

#include <util/irep.h>

#include "perf_path.h"

#include <cstddef>
#include <optional>
#include <set>
#include <vector>

/// An argument of a function that the function reads in full (in the worst
/// case), in time linear in the size of the object it points to.
struct perf_traversed_argumentt
{
  /// Index of the pointer argument.
  std::size_t pointer;
  /// Index of the argument that bounds the length of the traversal, if any
  /// (e.g. the third argument of memchr). If there is none, the traversal
  /// stops at a terminator (zero byte, NULL link).
  std::optional<std::size_t> length;
  /// True if this argument is walked as a linked list.
  bool list = false;
  /// For function summaries: the steps from the object the argument points
  /// to, to the object traversed (empty: that object itself). For example,
  /// a list walk from `p0->state.httphdrs.head` has the steps
  /// `.state.httphdrs.head->*`.
  std::vector<perf_path_stept> path;
  /// For list walks found in function bodies: the link member (`next`).
  perf_fieldt link;
  /// For function summaries: the members the traversal reads (including
  /// those on the path). The traversal's result can only change if one of
  /// them, or (if reads_untyped) memory accessed through a pointer to a
  /// non-struct type, is written.
  std::set<perf_fieldt> read_fields;
  /// True if the traversal reads memory through pointers to types other
  /// than structs (string bytes, arrays of scalars).
  bool reads_untyped = true;
};

/// How a function traverses its arguments.
struct perf_traversalt
{
  /// The arguments read in full, in the worst case. A redundant traversal
  /// needs at least one of them to be loop invariant.
  std::vector<perf_traversed_argumentt> arguments;
  /// True for comparison functions (strcmp, memcmp, ...): these stop at the
  /// first difference, so they are only redundant if all of their arguments
  /// are loop invariant.
  bool comparison = false;
  /// True if the traversal is a linked-list walk rather than an array scan.
  bool list = false;
};

/// The effects of calling a function, from the caller's point of view.
struct perf_effectst
{
  /// The function performs input/output or other side effects that do not
  /// write memory of the caller (printf, write, ...).
  bool io = false;
  /// The function allocates or releases memory (malloc, free, ...).
  bool allocates = false;
  /// The function may write anything: memory reachable from its arguments,
  /// global variables, or objects whose address escaped.
  bool unknown = false;
  /// The function may write memory through pointers to types other than
  /// structs (bytes, scalars, pointers) that may point anywhere, e.g. into
  /// a block it loaded from a parameter's object. Its writes to members of
  /// struct types are all in written_fields (unless `unknown`), so these
  /// writes can only modify members whose address is taken.
  bool untyped_writes_anywhere = false;
  /// Indices of pointer arguments through which the function may write.
  std::set<std::size_t> written_arguments;
  /// If set, the function may write through all pointer arguments from this
  /// index on (e.g. the variadic arguments of sscanf).
  std::optional<std::size_t> written_arguments_from;
  /// Members of struct and union types that the function may write, through
  /// any pointer (field-based). A write to a member whose address is not
  /// taken anywhere is recorded only here, even if the pointer it is written
  /// through may point anywhere (see perf_path.h).
  std::set<perf_fieldt> written_fields;
  /// Global variables that the function may assign by name (other than
  /// members recorded in written_fields).
  std::set<irep_idt> written_globals;

  /// Functions that write more members than this are taken to write any
  /// member (written_fields is then perf_fieldt::any()).
  static const std::size_t max_written_fields = 400;

  /// True if the call has no effect visible to the caller.
  bool is_pure() const
  {
    return !io && !allocates && !unknown && !untyped_writes_anywhere &&
           written_arguments.empty() && !written_arguments_from.has_value() &&
           written_fields.empty() && written_globals.empty();
  }

  /// True if the call writes no memory of the caller (it may perform
  /// input/output and allocate or release memory).
  bool writes_nothing() const
  {
    return !unknown && !untyped_writes_anywhere && written_arguments.empty() &&
           !written_arguments_from.has_value() && written_fields.empty() &&
           written_globals.empty();
  }

  /// True if the call may write through argument \p index.
  bool writes_argument(std::size_t index) const
  {
    return unknown || untyped_writes_anywhere ||
           written_arguments.count(index) != 0 ||
           (written_arguments_from.has_value() &&
            index >= *written_arguments_from);
  }

  /// Join: the effects of either this or \p other.
  /// \return true if this changed
  bool join(const perf_effectst &other);
};

/// The kinds of accumulating operations that the F4 detector looks for.
enum class perf_accumulationt
{
  /// Appends to a zero-terminated string after finding its end (strcat).
  STRING_APPEND,
  /// Returns a new string made of the argument and something else; quadratic
  /// if the result is assigned back to the argument (g_strconcat).
  STRING_CONCAT_NEW,
  /// Appends to a linked list after walking to its end (g_list_append).
  LIST_APPEND,
  /// Re-allocates a block (realloc).
  REALLOC
};

/// Information on an accumulating function.
struct perf_accumulatort
{
  perf_accumulationt kind;
  /// The argument holding the accumulated object.
  std::size_t target;
  /// For REALLOC: the size arguments (their product is the new size).
  std::vector<std::size_t> size_arguments;
  /// For STRING_APPEND: true if the function appends in place and returns
  /// its target (strcat), false if it may return a new block that the caller
  /// must store (xmlStrcat).
  bool in_place = false;
};

/// Information about the formatted-output functions that write a string
/// (sprintf and its fortified variants).
struct perf_formattert
{
  /// The destination buffer.
  std::size_t destination;
  /// The format string.
  std::size_t format;
};

/// \return the traversal summary of library function \p name, or nullptr
const perf_traversalt *perf_library_traversal(const irep_idt &name);

/// \return the effects of library function \p name, or an empty optional if
///   the function is not known
std::optional<perf_effectst> perf_library_effects(const irep_idt &name);

/// \return the accumulation summary of library function \p name, or nullptr
const perf_accumulatort *perf_library_accumulator(const irep_idt &name);

/// \return the index of the argument of library function \p name whose
///   value its cost is linear in (the length of memcpy, memmove, memset,
///   ...), or an empty optional
std::optional<std::size_t>
perf_library_linear_cost_argument(const irep_idt &name);

/// \return the formatted-output summary of library function \p name, or
///   nullptr
const perf_formattert *perf_library_formatter(const irep_idt &name);

/// \return true if \p name is a function that writes a string to its first
///   argument from its start (strcpy, sprintf, memset, ...), i.e. one that
///   resets an accumulating buffer when called on the buffer itself
bool perf_library_string_overwrite(const irep_idt &name);

/// What a removal from, or an insertion into, a collection moves (F9c).
enum class perf_removal_kindt
{
  /// A removal by value: a search, then a shift of the items after the
  /// match or an unlink (Java's `List.remove(Object)`, GLib's
  /// `g_ptr_array_remove` and `g_list_remove`).
  BY_VALUE,
  /// A removal at a position: the items after it move down (Java's
  /// `ArrayList.remove(int)`, GLib's `g_ptr_array_remove_index`).
  AT_INDEX,
  /// A removal at the front: all remaining items move down (also the
  /// consumption of the front of a buffer, `memmove(b, b + k, len - k)`).
  FRONT,
  /// An insertion at a position: the items after it move up.
  INSERT,
  /// An insertion at the front: all items move up (`g_string_prepend`).
  INSERT_FRONT
};

/// \return "by value", "at an index" (also for an insertion) or "at the
///   front"
const char *as_string(perf_removal_kindt kind);

/// A library function that removes an item from a collection, or inserts
/// one at a position, at a cost linear in the collection's size (GLib's
/// arrays, lists and strings).
struct perf_library_removalt
{
  perf_removal_kindt kind;
  /// The argument that points to the collection.
  std::size_t collection;
  /// AT_INDEX and INSERT: the argument that holds the position.
  std::optional<std::size_t> position;
  /// BY_VALUE on a linked list: the argument that holds the value searched
  /// for (a removal of the head's own value is not a search).
  std::optional<std::size_t> value;
  /// True for a linked list (GList, GSList, GQueue): a removal searches by
  /// walking, a removal at the head costs a constant.
  bool list = false;
};

/// \return the removal summary of library function \p name, or nullptr
const perf_library_removalt *perf_library_removal(const irep_idt &name);

/// \return true if \p name moves memory with the semantics of `memmove`
///   (arguments destination, source, length)
bool perf_library_memmove(const irep_idt &name);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_LIBRARY_H
