/*******************************************************************\

Module: ANSI-C Linking

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// ANSI-C Linking

#ifndef CPROVER_LINKING_LINKING_CLASS_H
#define CPROVER_LINKING_LINKING_CLASS_H

#include <util/namespace.h>
#include <util/rename_symbol.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include "casting_replace_symbol.h"

#include <optional>
#include <unordered_set>

class anonymous_tag_equivalencet;
class message_handlert;

class linkingt
{
public:
  linkingt(
    symbol_table_baset &_main_symbol_table,
    message_handlert &_message_handler)
    : main_symbol_table(_main_symbol_table),
      ns(_main_symbol_table),
      message_handler(_message_handler)
  {
  }

  /// Merges the symbol table \p src_symbol_table into `main_symbol_table`,
  /// renaming symbols from \p src_symbol_table when necessary.
  /// \return True, iff linking failed with unresolvable conflicts.
  bool link(const symbol_table_baset &src_symbol_table);

  rename_symbolt rename_main_symbol, rename_new_symbol;
  casting_replace_symbolt object_type_updates;

  /// Inline definitions are renamed when they collide with a definition that
  /// refers to differently defined struct or union tags (see
  /// \ref rename_inline_definitions), so that calls in their translation unit
  /// use them. The address of the function is the address of the one function
  /// with external linkage, though (C11 6.2.2p2, 6.5.9p6). Replace each
  /// address of a renamed inline definition in \p expr, to which
  /// \ref rename_new_symbol has been applied, by the address of the function
  /// with the original name, cast to the original pointer type.
  /// \param [in,out] expr: expression of the symbol table being linked in
  /// \return True if, and only if, \p expr was not modified.
  bool restore_inline_definition_addresses(exprt &expr) const;

protected:
  enum renamingt
  {
    NO_RENAMING,
    RENAME_OLD,
    RENAME_NEW
  };

  renamingt needs_renaming_type(
    const symbolt &old_symbol,
    const symbolt &new_symbol,
    anonymous_tag_equivalencet &tag_equivalence);

  renamingt
  needs_renaming_non_type(const symbolt &old_symbol, const symbolt &new_symbol);

  renamingt needs_renaming(
    const symbolt &old_symbol,
    const symbolt &new_symbol,
    anonymous_tag_equivalencet &tag_equivalence)
  {
    if(new_symbol.is_type)
      return needs_renaming_type(old_symbol, new_symbol, tag_equivalence);
    else
      return needs_renaming_non_type(old_symbol, new_symbol);
  }

  std::unordered_map<irep_idt, irep_idt> rename_symbols(
    const symbol_table_baset &,
    const std::unordered_set<irep_idt> &needs_to_be_renamed);

  /// Renames the function definitions of \p src_symbol_table that collide
  /// with a function definition in `main_symbol_table` when either is an
  /// inline definition and their types differ only in the definitions of the
  /// struct or union tags they refer to (because the translation units define
  /// the tags differently).
  /// \param src_symbol_table: the symbol table being linked in
  /// \param [in,out] new_identifiers: renaming of symbols of
  ///   \p src_symbol_table, extended by the renamed functions
  void rename_inline_definitions(
    const symbol_table_baset &src_symbol_table,
    std::unordered_map<irep_idt, irep_idt> &new_identifiers);

  /// The original identifiers of the inline definitions renamed by
  /// \ref rename_inline_definitions, by their new identifiers
  std::unordered_map<irep_idt, irep_idt> renamed_inline_definitions;

  void copy_symbols(
    const symbol_table_baset &,
    const std::unordered_map<irep_idt, irep_idt> &);

  void duplicate_non_type_symbol(
    symbolt &old_symbol,
    symbolt &new_symbol);

  void duplicate_code_symbol(
    symbolt &old_symbol,
    symbolt &new_symbol);

  void duplicate_object_symbol(
    symbolt &old_symbol,
    symbolt &new_symbol);

  /// One of \p old_symbol and \p new_symbol is a function, the other one an
  /// object. A native linker resolves the symbol to the object if the object
  /// is defined and the function is only declared or weakly defined; of two
  /// weak definitions, it keeps the one linked first. In those cases, replace
  /// a function in the main symbol table by the object (which invalidates
  /// \p old_symbol), and have the uses of the function access the object (see
  /// casting_replace_symbolt).
  /// \param old_symbol: the symbol in the main symbol table
  /// \param new_symbol: the symbol of the same name being linked
  /// \return True, iff the object overrides the function.
  bool object_overrides_function(
    const symbolt &old_symbol,
    const symbolt &new_symbol);

  bool adjust_object_type(
    const symbolt &old_symbol,
    const symbolt &new_symbol,
    bool &set_to_new);

  /// Accept two declarations of an object whose types \ref adjust_object_type
  /// cannot reconcile, if at most one of them is a definition and each
  /// declaration is no larger than the definition (or, without a definition,
  /// the larger declaration). The linked program then has a single object of
  /// the type of the definition, and the uses of the object where it is
  /// declared with another type access its bytes as that type (see
  /// \ref casting_replace_symbolt), as with a native linker.
  /// \param old_symbol: the symbol in `main_symbol_table`
  /// \param new_symbol: the symbol being linked in
  /// \return whether to use the type of \p new_symbol, or an empty optional if
  ///   the types cannot be reconciled
  std::optional<bool>
  reinterpret_object_type(const symbolt &old_symbol, const symbolt &new_symbol);

  struct adjust_type_infot
  {
    adjust_type_infot(
      const symbolt &_old_symbol,
      const symbolt &_new_symbol):
      old_symbol(_old_symbol),
      new_symbol(_new_symbol),
      set_to_new(false)
    {
    }

    const symbolt &old_symbol;
    const symbolt &new_symbol;
    bool set_to_new;
    std::unordered_set<irep_idt> o_symbols;
    std::unordered_set<irep_idt> n_symbols;
  };

  bool adjust_object_type_rec(
    const typet &type1,
    const typet &type2,
    adjust_type_infot &info);

  void duplicate_type_symbol(
    symbolt &old_symbol,
    const symbolt &new_symbol);

  symbol_table_baset &main_symbol_table;
  namespacet ns;
  message_handlert &message_handler;

  irep_idt rename(const symbol_table_baset &, const irep_idt &);

  // the new IDs created by renaming
  std::unordered_set<irep_idt> renamed_ids;
};

#endif // CPROVER_LINKING_LINKING_CLASS_H
