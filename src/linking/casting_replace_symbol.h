/*******************************************************************\

Module: ANSI-C Linking

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// ANSI-C Linking

#ifndef CPROVER_LINKING_CASTING_REPLACE_SYMBOL_H
#define CPROVER_LINKING_CASTING_REPLACE_SYMBOL_H

#include <util/replace_symbol.h>
#include <util/std_types.h>

#include <optional>

/// A variant of \ref replace_symbolt that does not require types to match, but
/// instead inserts type casts as needed when replacing one symbol by another.
class casting_replace_symbolt : public replace_symbolt
{
public:
  bool replace(exprt &dest) const override;

private:
  bool replace_symbol_expr(symbol_exprt &dest) const override;
};

/// Where a function is called through a declaration whose parameter or return
/// types differ from those of the function as linked, linking accepts types
/// of the same size (see linkingt::duplicate_code_symbol), for example a
/// `double _Complex` where a struct of two `double` is expected, which has
/// the representation of the complex number (C11 6.2.5p13). The arguments
/// and results of such calls are reinterpreted if either type is a struct,
/// union, complex, array or vector type, which a type cast cannot convert;
/// values of scalar types are converted as before (arguments by goto-symex,
/// results by a type cast).
///
/// \param declared_type: the type of the function at the call
/// \param linked_type: the type of the function as linked
/// \param index: the position of \p argument among the arguments
/// \param argument: an argument of the call
/// \return the reinterpretation of \p argument as the type of the parameter
///   of the linked function, or an empty optional if it is not to be
///   reinterpreted
std::optional<exprt> reinterpret_call_argument(
  const code_typet &declared_type,
  const code_typet &linked_type,
  std::size_t index,
  const exprt &argument);

/// See \ref reinterpret_call_argument.
/// \param declared_type: the type of the function at the call
/// \param result: the call, or its left-hand side
/// \param type: the return type of the function as declared at the call (for
///   the call itself) or as linked (for the left-hand side, which the
///   reinterpretation then is, as a byte extract can be assigned to)
/// \return the reinterpretation of \p result as \p type, or an empty
///   optional if it is not to be reinterpreted
std::optional<exprt> reinterpret_call_result(
  const code_typet &declared_type,
  const exprt &result,
  const typet &type);

#endif // CPROVER_LINKING_CASTING_REPLACE_SYMBOL_H
