/*******************************************************************\

Module: C Language Conversion

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// C Language Conversion

#ifndef CPROVER_ANSI_C_LITERALS_CONVERT_FLOAT_LITERAL_H
#define CPROVER_ANSI_C_LITERALS_CONVERT_FLOAT_LITERAL_H

#include <string>

#include <util/expr.h>

class source_locationt;

exprt convert_float_literal(
  const std::string &src,
  const source_locationt &source_location);

#endif // CPROVER_ANSI_C_LITERALS_CONVERT_FLOAT_LITERAL_H
