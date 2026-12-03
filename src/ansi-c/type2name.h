/*******************************************************************\

Module: Type Naming for C

Author: Daniel Kroening, kroening@cs.cmu.edu

\*******************************************************************/

/// \file
/// Type Naming for C

#ifndef CPROVER_ANSI_C_TYPE2NAME_H
#define CPROVER_ANSI_C_TYPE2NAME_H

#include <cstddef>
#include <string>

class namespacet;
class typet;

std::string type2name(const typet &type, const namespacet &ns);

/**
 * Constructs a string describing the given type, which can be used as part of
 * a `C` identifier. The resulting identifier is not guaranteed to uniquely
 * identify the type in all cases.
 * @param type Internal representation of the type to describe.
 * @param ns Namespace for looking up any types on which the `type` parameter
 *   depends.
 * @return An identifying string which can be used as part of a `C` identifier.
 */
std::string type_to_partial_identifier(const typet &type, const namespacet &ns);

/// Like type_to_partial_identifier, but of bounded length. type2name describes
/// the structure of a type in full, with every member of every struct, union
/// and enumerated type that it contains, which may take megabytes. If that
/// description has more than \p max_length characters, the result is the
/// identifier for its first \p prefix_length characters followed by '_' and
/// 16 hexadecimal digits of a hash (64-bit FNV-1a) of the whole description.
/// So the result names the same type in every translation unit, and different
/// types with a negligible probability of collision.
/// \param type: the type to describe
/// \param ns: namespace for looking up the types that \p type depends on
/// \param max_length: the longest description used in full
/// \param prefix_length: the length of the readable part of the result if the
///   description is longer than \p max_length
/// \return an identifying string which can be used as part of a C identifier
std::string type_to_bounded_partial_identifier(
  const typet &type,
  const namespacet &ns,
  std::size_t max_length = 128,
  std::size_t prefix_length = 64);

#endif // CPROVER_ANSI_C_TYPE2NAME_H
