/*******************************************************************\

Module: Fortran Language

Author: Kiro

\*******************************************************************/

/// \file
/// Printing expressions and types in Fortran notation, for traces and
/// property descriptions.

#ifndef CPROVER_FORTRAN_EXPR2FORTRAN_H
#define CPROVER_FORTRAN_EXPR2FORTRAN_H

#include <string>

class exprt;
class namespacet;
class typet;

/// \p expr in Fortran notation where there is one. Array elements are
/// shown as `name[offset]`, the offset from the first element, as the
/// front-end stores arrays in one dimension.
std::string expr2fortran(const exprt &expr, const namespacet &ns);

/// \p type as a Fortran type specifier, e.g. `INTEGER(4)`.
std::string type2fortran(const typet &type, const namespacet &ns);

#endif // CPROVER_FORTRAN_EXPR2FORTRAN_H
