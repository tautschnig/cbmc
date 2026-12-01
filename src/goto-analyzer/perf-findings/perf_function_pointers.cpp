/*******************************************************************\

Module: Performance findings: targets of calls through function pointers

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: targets of calls through function pointers

#include "perf_function_pointers.h"

#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <ansi-c/type2name.h>

#include "perf_util.h"

#include <algorithm>

void perf_function_pointerst::collect(const exprt &expr, const namespacet &ns)
{
  if(
    expr.id() == ID_address_of &&
    to_address_of_expr(expr).object().id() == ID_symbol &&
    to_address_of_expr(expr).object().type().id() == ID_code)
  {
    const irep_idt &identifier =
      to_symbol_expr(to_address_of_expr(expr).object()).identifier();
    auto &functions =
      by_signature[type2name(to_address_of_expr(expr).object().type(), ns)];
    if(
      std::find(functions.begin(), functions.end(), identifier) ==
      functions.end())
      functions.push_back(identifier);
    return;
  }
  for(const auto &op : expr.operands())
    collect(op, ns);
}

void perf_function_pointerst::collect(const goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : entry.second.body.instructions)
    {
      // The function operand of a call is not an address that is taken.
      if(instruction.is_function_call())
      {
        for(const auto &argument : instruction.call_arguments())
          collect(argument, ns);
        continue;
      }
      for(const auto &e : perf_read_expressions(instruction))
        collect(e, ns);
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    if(!entry.second.is_type && entry.second.type.id() != ID_code)
      collect(entry.second.value, ns);
  }
}

std::optional<std::vector<irep_idt>> perf_function_pointerst::candidates(
  const exprt &function,
  const namespacet &ns,
  std::size_t limit) const
{
  const exprt &f = skip_typecast(function);
  if(f.id() != ID_dereference)
    return {};
  const exprt &pointer = to_dereference_expr(f).pointer();
  if(
    pointer.type().id() != ID_pointer ||
    to_pointer_type(pointer.type()).base_type().id() != ID_code)
  {
    return {};
  }
  const auto entry = by_signature.find(
    type2name(to_pointer_type(pointer.type()).base_type(), ns));
  if(
    entry == by_signature.end() || entry->second.empty() ||
    entry->second.size() > limit)
  {
    return {};
  }
  return entry->second;
}
