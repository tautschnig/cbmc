/*******************************************************************\

Module: Aliases of functions and objects

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Aliases of functions and objects, declared using GCC's
/// `__attribute__((alias("target")))`

#ifndef CPROVER_LINKING_SYMBOL_ALIAS_H
#define CPROVER_LINKING_SYMBOL_ALIAS_H

#include <util/irep.h>

class namespacet;
class symbolt;

/// The C front end represents a function or object declared using GCC's
/// `__attribute__((alias("target")))` as a macro whose value is a symbol
/// expression naming the target.
/// \param symbol: the symbol to check
/// \return true iff \p symbol is such an alias
bool is_alias(const symbolt &symbol);

/// Follow an alias, and aliases of aliases, to the function or object they
/// name.
/// \param symbol: an alias, see \ref is_alias
/// \param ns: namespace to look up the targets in
/// \return the identifier of the function or object that \p symbol refers to,
///   or an empty identifier if a target is not in \p ns or the aliases form a
///   cycle
irep_idt alias_target(const symbolt &symbol, const namespacet &ns);

#endif // CPROVER_LINKING_SYMBOL_ALIAS_H
