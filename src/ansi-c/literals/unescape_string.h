/*******************************************************************\

Module: ANSI-C Language Conversion

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// ANSI-C Language Conversion

#ifndef CPROVER_ANSI_C_LITERALS_UNESCAPE_STRING_H
#define CPROVER_ANSI_C_LITERALS_UNESCAPE_STRING_H

#include <string>

/// Unescape the body of a character constant or string literal without
/// prefix: escape sequences denote single bytes, universal character names
/// are UTF-8 encoded, and other characters are copied (the source is UTF-8
/// encoded).
std::string unescape_string(const std::string &);
/// Unescape the body of a UTF-32 (and wide) character constant or string
/// literal: escape sequences denote single code units, universal character
/// names and the UTF-8 encoded characters of the source are code points.
std::basic_string<char32_t> unescape_wide_string(const std::string &);
/// Unescape the body of a UTF-16 (u) character constant or string literal:
/// escape sequences denote single code units, universal character names and
/// the UTF-8 encoded characters of the source are UTF-16 encoded.
std::basic_string<char16_t> unescape_utf16_string(const std::string &);

unsigned hex_to_unsigned(const char *, std::size_t digits);
unsigned octal_to_unsigned(const char *, std::size_t digits);

#endif // CPROVER_ANSI_C_LITERALS_UNESCAPE_STRING_H
