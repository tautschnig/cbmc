/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Recursive-descent parser for Fortran statements and program units.

#ifndef CPROVER_FORTRAN_FORTRAN_PARSER_H
#define CPROVER_FORTRAN_FORTRAN_PARSER_H

#include <util/source_location.h>

#include "fortran_parse_tree.h"
#include "fortran_source.h"

#include <stdexcept>

class fortran_syntax_errort : public std::runtime_error
{
public:
  fortran_syntax_errort(const source_locationt &_location, const std::string &m)
    : std::runtime_error(m), location(_location)
  {
  }
  source_locationt location;
};

/// Parse the statements of a source file into program units.
/// \throws fortran_syntax_errort for the first statement that does not
///   parse, or for a program unit that is not properly ended
fortran_filet fortran_parse(const fortran_prescan_resultt &source);

#endif // CPROVER_FORTRAN_FORTRAN_PARSER_H
