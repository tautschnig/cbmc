/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Recursive-descent parser for Fortran statements and program units.

#ifndef CPROVER_FORTRAN_FORTRAN_PARSER_H
#define CPROVER_FORTRAN_FORTRAN_PARSER_H

#include <util/exception_utils.h>
#include <util/source_location.h>

#include "fortran_parse_tree.h"
#include "fortran_source.h"

/// A statement or program unit that does not parse; the reason starts
/// with "syntax error: ".
class fortran_syntax_errort : public invalid_source_file_exceptiont
{
public:
  fortran_syntax_errort(
    const source_locationt &location,
    const std::string &message)
    : invalid_source_file_exceptiont("syntax error: " + message, location)
  {
  }
};

/// Parse the statements of a source file into program units.
/// \throws fortran_syntax_errort for the first statement that does not
///   parse, or for a program unit that is not properly ended
fortran_filet fortran_parse(const fortran_prescan_resultt &source);

#endif // CPROVER_FORTRAN_FORTRAN_PARSER_H
