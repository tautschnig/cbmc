/*******************************************************************\

Module: ANSI-C Linking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Identifiers of the type symbols that linking renames

#include "renamed_type_identifiers.h"

#include <util/symbol_table_base.h>

#include <ansi-c/anonymous_tag.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace
{
/// 64-bit FNV-1a hash of a sequence of strings and numbers. Unlike
/// std::hash, its value does not depend on the platform, so that the same
/// types get the same identifiers wherever they are linked.
class fnv1a_hasht
{
public:
  void add(std::uint64_t value)
  {
    for(int i = 0; i < 8; ++i)
      add_byte(static_cast<unsigned char>(value >> (8 * i)));
  }

  void add(const std::string &string)
  {
    // the length makes the encoding of a sequence unambiguous
    add(static_cast<std::uint64_t>(string.size()));
    for(const char c : string)
      add_byte(static_cast<unsigned char>(c));
  }

  std::uint64_t value() const
  {
    return hash;
  }

private:
  std::uint64_t hash = 0xcbf29ce484222325;

  void add_byte(unsigned char byte)
  {
    hash ^= byte;
    hash *= 0x100000001b3;
  }
};

/// Markers in the descriptions, distinct from the length of any string.
enum class markert : std::uint64_t
{
  RENAMED_TAG = UINT64_MAX,
  DESCRIBED_TAG = UINT64_MAX - 1,
  NEW_TAG = UINT64_MAX - 2
};

/// The description of the definition of a renamed type, except for the
/// renamed tags it refers to.
struct local_descriptiont
{
  /// The hash of the definition, where each renamed tag is a placeholder.
  std::uint64_t hash;
  /// The renamed tags, in the order of the placeholders.
  std::vector<irep_idt> renamed_tags;
};

class describert
{
public:
  describert(
    const std::unordered_set<irep_idt> &renamed,
    const std::function<irep_idt(const irep_idt &)> &final_identifier)
    : renamed(renamed), final_identifier(final_identifier)
  {
  }

  local_descriptiont operator()(const typet &type) const
  {
    local_descriptiont result;
    fnv1a_hasht hash;
    describe(type, hash, result.renamed_tags);
    result.hash = hash.value();
    return result;
  }

private:
  const std::unordered_set<irep_idt> &renamed;
  const std::function<irep_idt(const irep_idt &)> &final_identifier;

  void describe(
    const irept &irep,
    fnv1a_hasht &hash,
    std::vector<irep_idt> &renamed_tags) const
  {
    hash.add(id2string(irep.id()));

    const irept::subt &sub = irep.get_sub();
    hash.add(static_cast<std::uint64_t>(sub.size()));
    for(const auto &s : sub)
      describe(s, hash, renamed_tags);

    // The order of the named sub-trees depends on the numbering of the
    // strings in the string table; use the order of their names instead.
    std::vector<const irept::named_subt::value_type *> named_sub;
    for(const auto &n : irep.get_named_sub())
    {
      if(!irept::is_comment(n.first))
        named_sub.push_back(&n);
    }
    std::sort(
      named_sub.begin(),
      named_sub.end(),
      [](
        const irept::named_subt::value_type *a,
        const irept::named_subt::value_type *b)
      { return id2string(a->first) < id2string(b->first); });
    hash.add(static_cast<std::uint64_t>(named_sub.size()));

    const bool is_tag = irep.id() == ID_struct_tag ||
                        irep.id() == ID_union_tag || irep.id() == ID_c_enum_tag;
    const bool is_reference = is_tag || irep.id() == ID_symbol;

    for(const auto *n : named_sub)
    {
      hash.add(id2string(n->first));

      if(is_reference && n->first == ID_identifier)
      {
        const irep_idt &identifier = n->second.id();
        if(is_tag && renamed.find(identifier) != renamed.end())
        {
          hash.add(static_cast<std::uint64_t>(markert::RENAMED_TAG));
          renamed_tags.push_back(identifier);
        }
        else
          hash.add(id2string(final_identifier(identifier)));
      }
      else
        describe(n->second, hash, renamed_tags);
    }
  }
};

/// The length of a suffix `$` followed by 16 hexadecimal digits.
const std::size_t suffix_length = 17;

bool has_hash_suffix(const std::string &identifier)
{
  if(identifier.size() <= suffix_length)
    return false;

  const std::size_t start = identifier.size() - suffix_length;
  return identifier[start] == '$' &&
         std::all_of(
           identifier.begin() + start + 1,
           identifier.end(),
           [](char c)
           { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

/// The identifier that the new identifier of a renamed type starts with.
std::string base_identifier(const irep_idt &identifier)
{
  if(is_anonymous_tag(identifier))
    return id2string(anonymous_tag_name("").identifier);

  const std::string &s = id2string(identifier);
  if(has_hash_suffix(s))
    return s.substr(0, s.size() - suffix_length);
  return s;
}

std::string to_hex(std::uint64_t value)
{
  static const char digits[] = "0123456789abcdef";
  std::string result(16, '0');
  for(std::size_t i = 16; i > 0; --i)
  {
    result[i - 1] = digits[value & 0xf];
    value >>= 4;
  }
  return result;
}

/// The hash of the description of the renamed type \p root, given the
/// descriptions \p local of all renamed types without the renamed tags they
/// refer to.
std::uint64_t description_hash(
  const irep_idt &root,
  const std::unordered_map<irep_idt, local_descriptiont> &local)
{
  fnv1a_hasht hash;
  std::unordered_map<irep_idt, std::uint64_t> number;

  struct framet
  {
    const local_descriptiont *description;
    std::size_t next_tag;
  };
  std::vector<framet> stack;

  const auto enter = [&](const irep_idt &identifier)
  {
    number.emplace(identifier, number.size());
    const local_descriptiont &description = local.at(identifier);
    hash.add(description.hash);
    stack.push_back({&description, 0});
  };

  enter(root);

  while(!stack.empty())
  {
    framet &frame = stack.back();
    if(frame.next_tag == frame.description->renamed_tags.size())
    {
      stack.pop_back();
      continue;
    }

    const irep_idt &tag = frame.description->renamed_tags[frame.next_tag];
    ++frame.next_tag;

    const auto number_it = number.find(tag);
    if(number_it != number.end())
    {
      hash.add(static_cast<std::uint64_t>(markert::DESCRIBED_TAG));
      hash.add(number_it->second);
    }
    else
    {
      hash.add(static_cast<std::uint64_t>(markert::NEW_TAG));
      hash.add(base_identifier(tag));
      enter(tag); // invalidates frame
    }
  }

  return hash.value();
}
} // namespace

std::unordered_map<irep_idt, irep_idt> renamed_type_identifiers(
  const symbol_table_baset &symbol_table,
  const std::unordered_set<irep_idt> &renamed,
  const std::function<irep_idt(const irep_idt &)> &final_identifier)
{
  const describert describe{renamed, final_identifier};

  std::unordered_map<irep_idt, local_descriptiont> local;
  for(const irep_idt &identifier : renamed)
    local.emplace(
      identifier, describe(symbol_table.lookup_ref(identifier).type));

  std::unordered_map<irep_idt, irep_idt> result;
  for(const irep_idt &identifier : renamed)
  {
    result.emplace(
      identifier,
      base_identifier(identifier) + "$" +
        to_hex(description_hash(identifier, local)));
  }

  return result;
}
