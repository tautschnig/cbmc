/*******************************************************************\

Module: Symbolic Execution

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Symbolic Execution: whether an access is atomic, for the data-race check
/// of the memory model

#ifndef CPROVER_GOTO_SYMEX_RACE_ACCESS_H
#define CPROVER_GOTO_SYMEX_RACE_ACCESS_H

#include <util/type.h>

#include <optional>
#include <vector>

class exprt;
class namespacet;
class symbol_table_baset;

/// The path from an object to one of its parts: the names of components,
/// and race_index_step for an element (of any index).
using race_patht = std::vector<irep_idt>;

/// The step of a race_patht to an element of an array.
const irep_idt &race_index_step();

/// The comment of a dereference with which goto_symext::note_race_accesses
/// tells goto_symext::note_race_dereference how the program accesses the
/// objects that the dereference resolves to. (Its name is created only when
/// used, so that the names of the string table are those without the
/// data-race check.)
const irep_idt &race_access_comment();

/// A part of an object (or the object itself), with the types that the
/// program declares for them.
struct race_objectt
{
  /// The name of the object's symbol (level 0).
  irep_idt object;
  /// The part.
  race_patht path;
  /// The declared type of the part, and of the object.
  typet type;
  typet object_type;
  /// Whether the part, or a part (or object) that contains it, is of an
  /// atomic type (C11's `_Atomic`, ID_C_atomic).
  bool atomic = false;
  /// If the part is (in) a member of a union: the length of the path to the
  /// outermost such union, which an access of the part also accesses as a
  /// whole; its type, and whether it is atomic as \ref atomic says.
  std::optional<std::size_t> union_prefix;
  typet union_type;
  bool union_atomic = false;
};

/// The part of an object that \p expr (a symbol, or members and elements
/// of one; also a field-sensitive SSA expression) denotes, with the types
/// that the symbol table declares, or nothing if \p expr is no such part.
std::optional<race_objectt>
race_object(const exprt &expr, const namespacet &ns);

/// Extends \p object by \p step (see race_patht), following the declared
/// types; false if the part has no such component or element.
bool race_step(
  race_objectt &object,
  const irep_idt &step,
  const namespacet &ns);

/// Whether a part of an object of type \p type (not the object itself) is of
/// an atomic type.
bool has_atomic_part(const typet &type, const namespacet &ns);

/// Whether \p type is atomic, or all the parts of an object of the type
/// are of atomic types (a struct of atomic members, an array of atomic
/// elements).
bool is_all_atomic(const typet &type, const namespacet &ns);

/// Whether any type that \p symbol_table declares has the atomic qualifier.
bool has_atomic_types(const symbol_table_baset &symbol_table);

/// Whether the parts \p a and \p b of an object overlap (one contains the
/// other; elements are of any index).
bool race_paths_overlap(const race_patht &a, const race_patht &b);

/// How the program accesses a part of an object in an instruction, if the
/// types that it declares do not tell (see goto_symex_statet::race_views).
struct race_viewt
{
  irep_idt object;
  race_patht path;
  /// Whether the accesses are atomic.
  bool atomic = false;
  /// Whether the view is of reads, and of writes.
  bool read = false;
  bool write = false;
};

#endif // CPROVER_GOTO_SYMEX_RACE_ACCESS_H
