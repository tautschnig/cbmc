/*******************************************************************\

Module: ANSI-C Linking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Equivalence of types of two symbol tables up to the names of anonymous
/// tag types

#include "anonymous_tag_equivalence.h"

#include <util/namespace.h>
#include <util/std_types.h>
#include <util/symbol_table_base.h>

#include <ansi-c/anonymous_tag.h>

bool anonymous_tag_equivalencet::operator()(const irep_idt &identifier)
{
  assumed.clear();
  tentative.clear();

  if(!same_tags(identifier, identifier))
    return false;

  // All assumptions made while comparing hold: they relate the tags that
  // the comparison reached in the same way.
  known_same.insert(assumed.begin(), assumed.end());
  committed.insert(tentative.begin(), tentative.end());

  return true;
}

static bool is_tag_type(const irep_idt &id)
{
  return id == ID_struct_tag || id == ID_union_tag || id == ID_c_enum_tag;
}

static bool is_incomplete_struct_or_union(const typet &type)
{
  return (type.id() == ID_struct || type.id() == ID_union) &&
         to_struct_union_type(type).is_incomplete();
}

bool anonymous_tag_equivalencet::same_tags(
  const irep_idt &main_identifier,
  const irep_idt &identifier)
{
  const tag_pairt pair{main_identifier, identifier};

  if(known_same.find(pair) != known_same.end())
    return true;
  if(known_different.find(pair) != known_different.end())
    return false;

  if(main_identifier != identifier)
  {
    // Only an anonymous tag that the main symbol table does not have may
    // stand for an anonymous tag of the main symbol table with another
    // name, and only for one of them.
    if(
      !is_anonymous_tag(main_identifier) || !is_anonymous_tag(identifier) ||
      main_symbol_table.has_symbol(identifier))
    {
      return false;
    }

    const auto committed_it = committed.find(identifier);
    if(
      committed_it != committed.end() &&
      committed_it->second != main_identifier)
    {
      return false;
    }

    const auto tentative_it = tentative.find(identifier);
    if(
      tentative_it != tentative.end() &&
      tentative_it->second != main_identifier)
    {
      return false;
    }
  }

  // Assume the tags to be the same while comparing their definitions.
  if(!assumed.insert(pair).second)
    return true;

  if(main_identifier != identifier)
    tentative.emplace(identifier, main_identifier);

  const symbolt *main_symbol = nullptr;
  const symbolt *symbol = nullptr;
  if(
    main_ns.lookup(main_identifier, main_symbol) ||
    src_ns.lookup(identifier, symbol))
  {
    // a tag without a definition is not compared any further
    return main_identifier == identifier;
  }

  bool result;
  if(
    main_identifier == identifier &&
    is_incomplete_struct_or_union(main_symbol->type) !=
      is_incomplete_struct_or_union(symbol->type))
  {
    // As in linkingt::needs_renaming_type, a struct or union that is complete
    // in only one of the symbol tables is the same type. Two incomplete ones
    // are compared like other types: the C and the C++ front-end represent a
    // tag declared without a body differently, and linkingt renames one of
    // them.
    result = main_symbol->type.id() == symbol->type.id();
  }
  else
    result = same(main_symbol->type, symbol->type);

  if(!result)
    known_different.insert(pair);

  return result;
}

bool anonymous_tag_equivalencet::same(const irept &main_irep, const irept &irep)
{
  if(main_irep.id() != irep.id())
    return false;

  const bool is_tag = is_tag_type(irep.id());

  const irept::subt &main_sub = main_irep.get_sub();
  const irept::subt &sub = irep.get_sub();
  if(main_sub.size() != sub.size())
    return false;
  for(std::size_t i = 0; i < sub.size(); ++i)
  {
    if(!same(main_sub[i], sub[i]))
      return false;
  }

  // walk the named sub-trees in sync, ignoring comments, as irept::operator==
  // does
  const irept::named_subt &main_named_sub = main_irep.get_named_sub();
  const irept::named_subt &named_sub = irep.get_named_sub();
  auto main_it = main_named_sub.begin();
  auto it = named_sub.begin();
  while(main_it != main_named_sub.end() || it != named_sub.end())
  {
    if(main_it != main_named_sub.end() && irept::is_comment(main_it->first))
    {
      ++main_it;
      continue;
    }
    if(it != named_sub.end() && irept::is_comment(it->first))
    {
      ++it;
      continue;
    }
    if(
      main_it == main_named_sub.end() || it == named_sub.end() ||
      main_it->first != it->first)
    {
      return false;
    }

    if(is_tag && it->first == ID_identifier)
    {
      if(!same_tags(main_it->second.id(), it->second.id()))
        return false;
    }
    else if(!same(main_it->second, it->second))
      return false;

    ++main_it;
    ++it;
  }

  return true;
}
