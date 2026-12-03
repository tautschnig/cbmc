/*******************************************************************\

Module: Performance findings: targets of calls through function pointers

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: targets of calls through function pointers

#include "perf_function_pointers.h"

#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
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

/// \return the member that \p lhs selects, if it is a member of a struct or
///   union type
static std::optional<perf_function_pointerst::membert>
selected_member(const exprt &lhs)
{
  if(lhs.id() != ID_member)
    return {};
  const member_exprt &m = to_member_expr(lhs);
  const typet &type = m.struct_op().type();
  if(type.id() == ID_struct_tag)
    return {
      {to_struct_tag_type(type).get_identifier(), m.get_component_name()}};
  if(type.id() == ID_union_tag)
    return {{to_union_tag_type(type).get_identifier(), m.get_component_name()}};
  return {};
}

/// \return true if \p type is a pointer to a function
static bool is_function_pointer(const typet &type)
{
  return type.id() == ID_pointer &&
         to_pointer_type(type).base_type().id() == ID_code;
}

/// \return the function whose address \p value is, if it is one
static std::optional<irep_idt> function_address(const exprt &value)
{
  const exprt &v = skip_typecast(value);
  if(
    v.id() == ID_address_of &&
    to_address_of_expr(v).object().id() == ID_symbol &&
    to_address_of_expr(v).object().type().id() == ID_code)
  {
    return to_symbol_expr(to_address_of_expr(v).object()).identifier();
  }
  return {};
}

/// \return true if \p value is a null pointer or zero
static bool is_null(const exprt &value)
{
  const exprt &v = skip_typecast(value);
  return v.is_zero() ||
         (v.is_constant() && to_constant_expr(v).is_null_pointer());
}

static void add_unique(std::vector<irep_idt> &list, const irep_idt &f)
{
  if(std::find(list.begin(), list.end(), f) == list.end())
    list.push_back(f);
}

void perf_function_pointerst::collect_stored(
  const exprt &value,
  const std::optional<membert> &member,
  const namespacet &ns)
{
  if(member.has_value() && is_function_pointer(value.type()))
  {
    const exprt &v = skip_typecast(value);
    if(const auto f = function_address(v))
      add_unique(by_member[*member], *f);
    else if(
      v.id() == ID_symbol &&
      parameter_of.count(to_symbol_expr(v).identifier()) != 0)
    {
      member_parameters[*member].insert(
        parameter_of.at(to_symbol_expr(v).identifier()));
    }
    else if(!is_null(v))
      member_escaped.insert(*member);
    return;
  }
  // An initialiser that is a statement expression (Kani's vtables: `({
  // checks; {.drop = .., .3 = f, ..}; })`): the value of its last
  // statement.
  if(
    value.id() == ID_side_effect &&
    to_side_effect_expr(value).get_statement() == ID_statement_expression &&
    value.operands().size() == 1 && value.operands().front().id() == ID_code)
  {
    const codet &code = to_code(value.operands().front());
    if(code.get_statement() == ID_block && !code.operands().empty())
    {
      const exprt &last = code.operands().back();
      if(
        last.id() == ID_code &&
        to_code(last).get_statement() == ID_expression &&
        last.operands().size() == 1)
      {
        collect_stored(last.operands().front(), member, ns);
      }
    }
    return;
  }
  // The members of an initialiser of a struct (also in arrays of structs).
  if(value.id() == ID_struct && value.type().id() == ID_struct_tag)
  {
    const struct_tag_typet &tag = to_struct_tag_type(value.type());
    const auto &components = ns.follow_tag(tag).components();
    for(std::size_t i = 0; i < components.size() && i < value.operands().size();
        ++i)
    {
      collect_stored(
        value.operands()[i],
        membert{tag.get_identifier(), components[i].get_name()},
        ns);
    }
    return;
  }
  if(value.id() == ID_union && value.type().id() == ID_union_tag)
  {
    collect_stored(
      to_union_expr(value).op(),
      membert{
        to_union_tag_type(value.type()).get_identifier(),
        to_union_expr(value).get_component_name()},
      ns);
    return;
  }
  if(value.id() == ID_array || value.id() == ID_with)
  {
    for(const auto &op : value.operands())
      collect_stored(op, {}, ns);
  }
}

void perf_function_pointerst::collect(const goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    const auto &parameters = entry.second.parameter_identifiers;
    for(std::size_t i = 0; i < parameters.size(); ++i)
      parameter_of.emplace(parameters[i], parametert{entry.first, i});
  }
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : entry.second.body.instructions)
    {
      // The function operand of a call is not an address that is taken.
      if(instruction.is_function_call())
      {
        for(const auto &argument : instruction.call_arguments())
          collect(argument, ns);
        // What the call passes for parameters of function-pointer type.
        const exprt &callee = instruction.call_function();
        const auto &arguments = instruction.call_arguments();
        if(callee.id() == ID_symbol)
        {
          const irep_idt &name = to_symbol_expr(callee).identifier();
          for(std::size_t i = 0; i < arguments.size(); ++i)
          {
            if(!is_function_pointer(arguments[i].type()))
              continue;
            const parametert parameter{name, i};
            const exprt &a = skip_typecast(arguments[i]);
            if(const auto f = function_address(a))
              add_unique(passed_functions[parameter], *f);
            else if(
              a.id() == ID_symbol &&
              parameter_of.count(to_symbol_expr(a).identifier()) != 0)
            {
              passed_parameters[parameter].insert(
                parameter_of.at(to_symbol_expr(a).identifier()));
            }
            else if(!is_null(a))
              parameter_escaped.insert(parameter);
          }
        }
        // A call result stored in a member is not a known function.
        if(const auto member = selected_member(instruction.call_lhs()))
        {
          if(is_function_pointer(instruction.call_lhs().type()))
            member_escaped.insert(*member);
        }
        continue;
      }
      for(const auto &e : perf_read_expressions(instruction))
        collect(e, ns);
      if(instruction.is_assign())
      {
        // A parameter that its function assigns may hold other values.
        const exprt &lhs = instruction.assign_lhs();
        if(
          lhs.id() == ID_symbol && is_function_pointer(lhs.type()) &&
          parameter_of.count(to_symbol_expr(lhs).identifier()) != 0)
        {
          parameter_escaped.insert(
            parameter_of.at(to_symbol_expr(lhs).identifier()));
        }
        collect_stored(
          instruction.assign_rhs(),
          selected_member(instruction.assign_lhs()),
          ns);
      }
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    if(!entry.second.is_type && entry.second.type.id() != ID_code)
    {
      collect(entry.second.value, ns);
      collect_stored(entry.second.value, {}, ns);
    }
  }
  for(const auto &entry : by_signature)
    address_taken.insert(entry.second.begin(), entry.second.end());
}

perf_function_pointerst::sourcet perf_function_pointerst::passed(
  const parametert &parameter,
  std::set<parametert> &visited,
  std::vector<irep_idt> &result) const
{
  if(!visited.insert(parameter).second)
    return sourcet::KNOWN;
  // A function called through a pointer may get any value.
  if(
    parameter_escaped.count(parameter) != 0 ||
    address_taken.count(parameter.first) != 0)
  {
    return sourcet::COMPUTED;
  }
  const auto functions = passed_functions.find(parameter);
  const auto parameters = passed_parameters.find(parameter);
  // A function that the model does not call is an entry point: its
  // clients pass their own callbacks.
  if(
    functions == passed_functions.end() &&
    parameters == passed_parameters.end())
  {
    return sourcet::CLIENT;
  }
  if(functions != passed_functions.end())
  {
    for(const auto &f : functions->second)
      add_unique(result, f);
  }
  sourcet source = sourcet::KNOWN;
  if(parameters != passed_parameters.end())
  {
    for(const auto &p : parameters->second)
    {
      const sourcet s = passed(p, visited, result);
      if(s == sourcet::COMPUTED)
        return s;
      if(s == sourcet::CLIENT)
        source = s;
    }
  }
  return source;
}

std::optional<std::vector<irep_idt>>
perf_function_pointerst::member_candidates(const exprt &pointer) const
{
  const auto member = selected_member(skip_typecast(pointer));
  if(!member.has_value() || member_escaped.count(*member) != 0)
    return {};
  std::vector<irep_idt> result;
  const auto stored = by_member.find(*member);
  if(stored != by_member.end())
    result = stored->second;
  sourcet source = sourcet::KNOWN;
  const auto parameters = member_parameters.find(*member);
  if(parameters != member_parameters.end())
  {
    std::set<parametert> visited;
    for(const auto &p : parameters->second)
    {
      const sourcet s = passed(p, visited, result);
      if(s == sourcet::COMPUTED)
        return {};
      if(s == sourcet::CLIENT)
        source = s;
    }
  }
  // A callback of the library's clients: no candidates (unknown effects).
  if(source == sourcet::CLIENT)
    return std::vector<irep_idt>{};
  if(result.empty())
    return {};
  return result;
}

std::optional<std::vector<irep_idt>>
perf_function_pointerst::stored_candidates(const exprt &function) const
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
  return member_candidates(pointer);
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
  // A member that the model only sets to the addresses of functions.
  if(const auto stored = member_candidates(pointer))
  {
    if(stored->empty() || stored->size() > limit)
      return {};
    return stored;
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
