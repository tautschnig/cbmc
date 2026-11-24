/*******************************************************************\

Module: ANSI-C Linking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Identifiers of the type symbols that linking renames

#ifndef CPROVER_LINKING_RENAMED_TYPE_IDENTIFIERS_H
#define CPROVER_LINKING_RENAMED_TYPE_IDENTIFIERS_H

#include <util/irep.h>

#include <functional>
#include <unordered_map>
#include <unordered_set>

class symbol_table_baset;

/// Compute the new identifiers of the type symbols \p renamed of
/// \p symbol_table, which linking renames as they differ from the types of
/// the same name linked so far, or as they refer to renamed types.
///
/// A new identifier is the base identifier of the type, `$`, and 16
/// hexadecimal digits of a 64-bit hash of the definition of the type after
/// renaming:
/// - The base identifier is the identifier of the type without a suffix of
///   this form, which an earlier link may have added. For anonymous tags it
///   is `tag-#anon#`: the C front-end names an anonymous tag after its body
///   as far as the tags it refers to are complete in the translation unit
///   (see anonymous_tag_name), so that the same anonymous type may have
///   different identifiers.
/// - The hash covers the definition without its comments (as compared by
///   `irept::operator==`), where a tag in \p renamed is represented by its
///   base identifier and its own definition, recursively, in a depth-first
///   traversal that represents a tag it has visited already by its position
///   in the traversal, and any other identifier by \p final_identifier of it.
///
/// Renamed types thus get the same identifier, in the same or in different
/// linking steps or links, if they have the same base identifier and the
/// same definition after renaming, and the renamed types they refer to,
/// transitively, do as well. The length of the identifiers does not depend
/// on the types. Types with different definitions after renaming get
/// different identifiers unless the hashes collide; linking compares the
/// definitions of types with the same identifier, and reports a conflict
/// if they differ.
/// \param symbol_table: the symbol table being linked
/// \param renamed: the identifiers of the type symbols of \p symbol_table that
///   are renamed
/// \param final_identifier: maps the identifier of a symbol that is not in
///   \p renamed to its identifier after linking
/// \return the new identifier of each symbol in \p renamed
std::unordered_map<irep_idt, irep_idt> renamed_type_identifiers(
  const symbol_table_baset &symbol_table,
  const std::unordered_set<irep_idt> &renamed,
  const std::function<irep_idt(const irep_idt &)> &final_identifier);

#endif // CPROVER_LINKING_RENAMED_TYPE_IDENTIFIERS_H
