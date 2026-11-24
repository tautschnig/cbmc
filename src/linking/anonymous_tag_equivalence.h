/*******************************************************************\

Module: ANSI-C Linking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Equivalence of types of two symbol tables up to the names of anonymous
/// tag types

#ifndef CPROVER_LINKING_ANONYMOUS_TAG_EQUIVALENCE_H
#define CPROVER_LINKING_ANONYMOUS_TAG_EQUIVALENCE_H

#include <util/irep.h>

#include <set>
#include <unordered_map>
#include <utility>

class namespacet;
class symbol_table_baset;

/// Decides whether a struct, union or enum tag of the main symbol table and
/// the tag of the same name in a symbol table being linked are the same type,
/// where an anonymous tag of the symbol table being linked may stand for an
/// anonymous tag of the main symbol table with another name.
///
/// The C front-end names an anonymous struct or union after its body (see
/// anonymous_tag_name), as described by type2name when the anonymous type is
/// declared. That description includes the bodies of the named tags that the
/// anonymous type refers to, as far as they are complete at that point. Two
/// translation units with the same types may thus give an anonymous type
/// different names, for example if one of them completes a struct that the
/// anonymous type points to before the anonymous type and the other one
/// after it. A named struct with a member of such an anonymous type then
/// differs between the translation units, although C11 6.2.7 makes the types
/// compatible.
///
/// Types are compared as with `==`, except at tags: two tags are the same if
/// their definitions (in their respective symbol tables) are, assuming the
/// tags themselves to be the same while comparing their definitions (so that
/// recursive types can be compared). As in linkingt::needs_renaming_type, a
/// struct or union tag that is incomplete in one of the symbol tables is the
/// same as the complete tag of the same name in the other one; two incomplete
/// tags are compared like other types (a C and a C++ translation unit
/// represent a tag declared without a body differently). Two tags with
/// different names are the same only if both are anonymous, the one of the
/// symbol table being linked is not a symbol of the main symbol table,
/// and it does not stand for another anonymous tag of the main symbol table.
class anonymous_tag_equivalencet
{
public:
  /// \param main_symbol_table: the symbol table linked so far
  /// \param main_ns: a namespace of \p main_symbol_table
  /// \param src_ns: a namespace of the symbol table being linked
  anonymous_tag_equivalencet(
    const symbol_table_baset &main_symbol_table,
    const namespacet &main_ns,
    const namespacet &src_ns)
    : main_symbol_table(main_symbol_table), main_ns(main_ns), src_ns(src_ns)
  {
  }

  /// Decide whether the tag \p identifier of the main symbol table and the
  /// tag of the same name of the symbol table being linked are the same type.
  /// If they are, the anonymous tags of the symbol table being linked that
  /// have to stand for anonymous tags of the main symbol table with other
  /// names are added to \ref tag_map.
  /// \param identifier: the identifier of a struct, union or enum tag that
  ///   both symbol tables have
  /// \return true if the tags are the same type
  bool operator()(const irep_idt &identifier);

  /// The anonymous tags of the symbol table being linked that stand for an
  /// anonymous tag of the main symbol table with another name, mapped to the
  /// name in the main symbol table.
  const std::unordered_map<irep_idt, irep_idt> &tag_map() const
  {
    return committed;
  }

private:
  const symbol_table_baset &main_symbol_table;
  const namespacet &main_ns;
  const namespacet &src_ns;

  using tag_pairt = std::pair<irep_idt, irep_idt>;

  /// Anonymous tags that stand for anonymous tags of the main symbol table
  /// with another name, as established by successful comparisons.
  std::unordered_map<irep_idt, irep_idt> committed;

  /// Pairs (main tag, tag being linked) that are known to be the same type,
  /// and that are known to be different types.
  std::set<tag_pairt> known_same, known_different;

  /// Pairs of tags assumed to be the same type during the comparison that
  /// \ref operator() makes.
  std::set<tag_pairt> assumed;

  /// The anonymous tags that stand for anonymous tags with another name
  /// during the comparison that \ref operator() makes.
  std::unordered_map<irep_idt, irep_idt> tentative;

  bool same_tags(const irep_idt &main_identifier, const irep_idt &identifier);
  bool same(const irept &main_irep, const irept &irep);
};

#endif // CPROVER_LINKING_ANONYMOUS_TAG_EQUIVALENCE_H
