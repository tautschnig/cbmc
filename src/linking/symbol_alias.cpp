/*******************************************************************\

Module: Aliases of functions and objects

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Aliases of functions and objects, declared using GCC's
/// `__attribute__((alias("target")))`

#include "symbol_alias.h"

#include <util/invariant.h>
#include <util/namespace.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include <unordered_set>

bool is_alias(const symbolt &symbol)
{
  return symbol.is_macro && !symbol.is_type && symbol.value.id() == ID_symbol;
}

irep_idt alias_target(const symbolt &symbol, const namespacet &ns)
{
  PRECONDITION(is_alias(symbol));

  std::unordered_set<irep_idt> seen{symbol.name};
  const symbolt *current = &symbol;

  while(is_alias(*current))
  {
    const irep_idt &target = to_symbol_expr(current->value).identifier();
    if(!seen.insert(target).second || ns.lookup(target, current))
      return irep_idt{};
  }

  return current->name;
}
