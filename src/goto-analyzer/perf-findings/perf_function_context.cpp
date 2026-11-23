/*******************************************************************\

Module: Performance findings: per-function alias information

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: per-function alias information

#include "perf_function_context.h"

#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <langapi/language_util.h>

#include "perf_library.h"
#include "perf_util.h"

function_contextt::function_contextt(
  const irep_idt &function_id,
  const goto_functiont &goto_function,
  const namespacet &ns,
  const summariest &summaries)
  : function_id{function_id},
    goto_function{goto_function},
    ns{ns},
    summaries{summaries},
    local_may_alias{goto_function}
{
  for(std::size_t i = 0; i < goto_function.parameter_identifiers.size(); ++i)
  {
    parameter_index[goto_function.parameter_identifiers[i]] = i;
  }
  for(const auto &instruction : goto_function.body.instructions)
  {
    if(
      instruction.is_function_call() &&
      instruction.call_lhs().id() == ID_symbol &&
      instruction.call_lhs().type().id() == ID_pointer)
    {
      opaque_pointers.insert(
        to_symbol_expr(instruction.call_lhs()).identifier());
    }
  }
}

bool function_contextt::is_short_literal_pointer(
  const irep_idt &identifier,
  std::size_t limit) const
{
  if(modified_globals == nullptr || modified_globals->count(identifier) != 0)
    return false;
  const symbolt *symbol = nullptr;
  if(ns.lookup(identifier, symbol) || !symbol->is_file_local)
    return false;
  const exprt &value = skip_typecast(symbol->value);
  if(value.id() != ID_address_of)
    return false;
  const exprt &object = to_address_of_expr(value).object();
  const exprt &array =
    object.id() == ID_index ? to_index_expr(object).array() : object;
  return array.id() == ID_string_constant &&
         to_string_constant(array).value().size() <= limit;
}

std::string function_contextt::to_string(const exprt &expr) const
{
  return from_expr(ns, function_id, expr);
}

perf_effectst function_contextt::call_effects(const irep_idt &callee) const
{
  if(callee.empty())
  {
    perf_effectst effects;
    effects.unknown = true;
    return effects;
  }
  if(const auto library = perf_library_effects(callee))
    return *library;
  const auto summary = summaries.find(callee);
  if(summary != summaries.end())
    return summary->second.effects;
  perf_effectst effects;
  effects.unknown = true;
  return effects;
}

const perf_traversalt *
function_contextt::call_traversal(const irep_idt &callee) const
{
  if(const auto library = perf_library_traversal(callee))
    return library;
  const auto summary = summaries.find(callee);
  if(
    summary != summaries.end() &&
    !summary->second.traversal.arguments.empty() &&
    summary->second.effects.is_pure())
  {
    return &summary->second.traversal;
  }
  return nullptr;
}

pointer_targetst function_contextt::targets(
  goto_programt::const_targett t,
  const exprt &pointer) const
{
  pointer_targetst result;
  // local_may_aliast gives the result of a call, and an uninitialised
  // pointer, an alias set without any object: it may point anywhere.
  bool known = false;
  for(const exprt &object : local_may_alias.get(t, pointer))
  {
    if(
      object.id() == ID_symbol &&
      parameter_index.count(to_symbol_expr(object).identifier()) == 0 &&
      !is_global(to_symbol_expr(object).identifier()))
    {
      // Another local pointer: its own targets are in the same set, unless
      // it holds the result of a call, which may point anywhere.
      if(opaque_pointers.count(to_symbol_expr(object).identifier()) != 0)
      {
        known = true;
        result.unknown = true;
      }
      continue;
    }
    known = true;
    if(object.id() == ID_unknown || object.id() == ID_integer_address_object)
      result.unknown = true;
    else if(object.id() == ID_null_object)
    {
    }
    else if(object.id() == ID_dynamic_object)
      result.heap = true;
    else if(object.id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(object).identifier();
      const auto parameter = parameter_index.find(identifier);
      if(parameter != parameter_index.end())
      {
        result.parameters.insert(parameter->second);
        result.foreign = true;
      }
      else if(is_global(identifier))
      {
        result.foreign = true;
        result.global_pointers.insert(identifier);
      }
    }
    else if(object.id() == ID_address_of)
    {
      const exprt &target = to_address_of_expr(object).object();
      const exprt &root = perf_lhs_root(target);
      if(root.id() == ID_string_constant)
        result.string_literal = true;
      else if(root.id() == ID_symbol)
      {
        const irep_idt &identifier = to_symbol_expr(root).identifier();
        result.objects.insert(identifier);
        if(is_global(identifier))
          result.foreign = true;
      }
      else
        result.unknown = true;
    }
    else
      result.unknown = true;
  }
  if(!known)
    result.unknown = true;
  return result;
}

bool function_contextt::may_alias(
  goto_programt::const_targett t,
  const exprt &a,
  const exprt &b) const
{
  if(local_may_alias.aliases(t, a, b))
    return true;
  const pointer_targetst ta = targets(t, a);
  const pointer_targetst tb = targets(t, b);
  return ta.unknown || tb.unknown || (ta.foreign && tb.foreign);
}

perf_effectst function_contextt::write_effect(
  goto_programt::const_targett t,
  const exprt &pointer) const
{
  perf_effectst result;
  const pointer_targetst target = targets(t, pointer);
  if(target.unknown)
    result.unknown = true;
  for(const auto &object : target.objects)
  {
    if(is_global(object))
      result.unknown = true;
  }
  // A global pointer that is not a parameter.
  if(target.foreign && target.parameters.empty() && target.objects.empty())
    result.unknown = true;
  result.written_arguments = target.parameters;
  return result;
}

perf_effectst function_contextt::lhs_effect(
  goto_programt::const_targett t,
  const exprt &lhs) const
{
  perf_effectst result;
  const exprt &root = perf_lhs_root(lhs);
  if(root.id() == ID_symbol)
  {
    if(is_global(to_symbol_expr(root).identifier()))
      result.unknown = true;
  }
  else if(root.id() == ID_dereference)
    return write_effect(t, to_dereference_expr(root).pointer());
  else
    result.unknown = true;
  return result;
}
