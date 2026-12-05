/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Syntax check of format specifications (F2023 13.3).

#ifndef CPROVER_FORTRAN_FORTRAN_FORMAT_H
#define CPROVER_FORTRAN_FORTRAN_FORMAT_H

#include "fortran_source.h"

#include <string>

/// Check the format specification that starts at `begin` in the text of
/// `statement` (a FORMAT statement or a character literal).
/// \return an error message, or an empty string if the specification is
///   well formed
std::string fortran_check_format(
  const std::string &text,
  std::size_t begin,
  const fortran_source_statementt &statement);

#endif // CPROVER_FORTRAN_FORTRAN_FORMAT_H
