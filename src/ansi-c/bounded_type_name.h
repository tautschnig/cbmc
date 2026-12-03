/*******************************************************************\

Module: Type Naming for C

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Names of bounded length for types described by type2name

#ifndef CPROVER_ANSI_C_BOUNDED_TYPE_NAME_H
#define CPROVER_ANSI_C_BOUNDED_TYPE_NAME_H

#include <util/invariant.h>

#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>

/// The first characters of \p type_name, at most \p length, not splitting a
/// UTF-8 sequence.
inline std::string
type_name_prefix(const std::string &type_name, std::size_t length)
{
  if(type_name.size() <= length)
    return type_name;

  while(length > 0 &&
        (static_cast<unsigned char>(type_name[length]) & 0xc0) == 0x80)
  {
    --length;
  }

  return type_name.substr(0, length);
}

/// 16 hexadecimal digits of a 64-bit FNV-1a hash of \p type_name, which is
/// the same on every platform.
inline std::string type_name_hash(const std::string &type_name)
{
  std::uint64_t hash = 0xcbf29ce484222325;
  for(const char c : type_name)
  {
    hash ^= static_cast<unsigned char>(c);
    hash *= 0x100000001b3;
  }

  std::ostringstream digits;
  digits << std::hex << std::setw(16) << std::setfill('0') << hash;
  return digits.str();
}

/// type2name describes the structure of a type in full, with every member of
/// every struct, union and enumerated type that it contains, which may take
/// megabytes. This is \p type_name, such a description, if it has at most
/// \p max_length characters; otherwise its first \p prefix_length characters
/// followed by '#' and type_name_hash of the whole description. So the
/// result names the same type in every translation unit, and different types
/// with a negligible probability of collision.
/// \param type_name: the result of type2name
/// \param max_length: the longest description used in full
/// \param prefix_length: the length of the readable part of the result if the
///   description is longer than \p max_length
/// \return a name of the type of bounded length
inline std::string bounded_type_name(
  const std::string &type_name,
  std::size_t max_length = 128,
  std::size_t prefix_length = 64)
{
  PRECONDITION(prefix_length <= max_length);

  if(type_name.size() <= max_length)
    return type_name;

  return type_name_prefix(type_name, prefix_length) + "#" +
         type_name_hash(type_name);
}

#endif // CPROVER_ANSI_C_BOUNDED_TYPE_NAME_H
