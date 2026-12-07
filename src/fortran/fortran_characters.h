/*******************************************************************\

Module: Fortran Character Classes

Author: Kiro

\*******************************************************************/

/// \file
/// Character classes of Fortran source (F2023 6.1), independent of the
/// C locale.

#ifndef CPROVER_FORTRAN_FORTRAN_CHARACTERS_H
#define CPROVER_FORTRAN_FORTRAN_CHARACTERS_H

/// A letter (F2023 6.1.2): A to Z and a to z.
inline bool fortran_is_letter(char c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/// A digit (F2023 6.1.3): 0 to 9.
inline bool fortran_is_digit(char c)
{
  return c >= '0' && c <= '9';
}

/// A character that may continue a name (F2023 6.2.2): a letter, a digit
/// or an underscore, and the dollar sign that compilers also accept.
inline bool fortran_is_name_char(char c)
{
  return fortran_is_letter(c) || fortran_is_digit(c) || c == '_' || c == '$';
}

#endif // CPROVER_FORTRAN_FORTRAN_CHARACTERS_H
