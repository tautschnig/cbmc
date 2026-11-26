/*******************************************************************\

Module: C/C++ Language Conversion

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// C/C++ Language Conversion

#ifndef CPROVER_ANSI_C_LITERALS_CONVERT_STRING_LITERAL_H
#define CPROVER_ANSI_C_LITERALS_CONVERT_STRING_LITERAL_H

#include <string>

#include <util/expr.h>

/// Convert a sequence of adjacent string literals to an expression.
/// \param src: the string literals, including their encoding prefixes,
///   quotes and escape sequences, e.g., `"abc" L"x\n"`
/// \param utf8_char8_t: whether the elements of a UTF-8 string literal have
///   type char8_t, i.e., unsigned char (C23 6.4.5p6), instead of char (C11)
/// \return a string_constantt for character and UTF-8 string literals, an
///   array for wide string literals
exprt convert_string_literal(const std::string &src, bool utf8_char8_t);

#endif // CPROVER_ANSI_C_LITERALS_CONVERT_STRING_LITERAL_H
