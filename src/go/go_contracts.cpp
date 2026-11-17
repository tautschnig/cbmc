/*******************************************************************\

Module: Go front-end: function contracts

Author: Kiro

\*******************************************************************/

/// \file
/// Function contracts for CBMC's contracts (DFCC): calls of
/// cprover.Requires and cprover.Ensures as the first statements of a
/// function become the clauses of the contract symbol `contract::<f>`
/// that `--enforce-contract` and `--replace-call-with-contract` use.

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/mathematical_expr.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/std_expr.h>
#include <util/symbol_table_base.h>

#include "go_convert.h"
#include "go_parse_tree.h"
#include "go_types.h"

/// Whether \p stmt is a call of the cprover function \p name.
bool go_convertert::is_contract_clause(const irept &stmt, const char *name)
{
  if(stmt.id() != "ExprStmt")
    return false;
  const irept &call = go_field(stmt, "X");
  return call.id() == "CallExpr" &&
         callee_object(call) == std::string{"cprover."} + name;
}

/// DFCC's __CPROVER_object_upto(pointer, size), declared if needed.
symbol_exprt go_convertert::object_upto_function()
{
  const irep_idt id = CPROVER_PREFIX "object_upto";
  code_typet type{
    {code_typet::parametert{pointer_type(empty_typet{})},
     code_typet::parametert{size_type()}},
    empty_typet{}};
  if(!symbol_table.has_symbol(id))
  {
    symbolt symbol{id, type, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = id;
    symbol_table.add(symbol);
  }
  return symbol_exprt{id, type};
}

irept go_convertert::convert_contract(
  const irep_idt &function,
  const code_typet &code_type,
  const irept &signature,
  const irept &body_node)
{
  const auto &statements = go_list(body_node, "List");
  std::size_t clauses = 0;
  while(clauses < statements.size() &&
        (is_contract_clause(statements[clauses], "Requires") ||
         is_contract_clause(statements[clauses], "Ensures") ||
         is_contract_clause(statements[clauses], "Assigns")))
  {
    ++clauses;
  }
  if(clauses == 0)
    return body_node;

  // The variables of the clauses: the return value (as in the C front-end,
  // __CPROVER_return_value), then the parameters.
  binding_exprt::variablest variables;
  const typet &return_type = code_type.return_type();
  if(return_type.id() != ID_empty)
    variables.emplace_back(CPROVER_PREFIX "return_value", return_type);
  for(const auto &parameter : code_type.parameters())
    variables.emplace_back(parameter.get_identifier(), parameter.type());

  // Named results denote (the components of) the return value.
  const auto &results = go_list(signature, "results");
  for(std::size_t i = 0; i < results.size(); ++i)
  {
    const irep_idt &object = results[i].get("obj");
    if(object.empty() || return_type.id() == ID_empty)
      continue;
    const symbol_exprt &value = variables.front();
    if(results.size() == 1)
      state.contract_results[object] = value;
    else
    {
      const struct_typet &tuple = to_struct_type(
        return_type.id() == ID_struct_tag
          ? ns.follow_tag(to_struct_tag_type(return_type))
          : return_type);
      state.contract_results[object] =
        member_exprt{value, tuple.components()[i]};
    }
  }

  code_with_contract_typet contract_type{
    code_type.parameters(), code_type.return_type()};
  bool failed = false;
  for(std::size_t i = 0; i < clauses; ++i)
  {
    const irept &call = go_field(statements[i], "X");
    if(is_contract_clause(statements[i], "Assigns"))
    {
      // Assigns(p, q, ...): the function may write *p, *q, ...
      for(const auto &argument : go_list(call, "Args"))
      {
        std::vector<exprt> obligations;
        state.contract_obligations = &obligations;
        exprt pointer = convert_expr(argument);
        state.contract_obligations = nullptr;
        // A target whose evaluation would panic (such as &p.f with p nil)
        // is none: the target is conditional on the obligations.
        const auto add_target = [&](exprt target)
        {
          if(!obligations.empty())
          {
            exprt targets{ID_expression_list};
            targets.add_to_operands(std::move(target));
            exprt group{ID_conditional_target_group, empty_typet{}};
            group.add_to_operands(conjunction(obligations));
            group.add_to_operands(std::move(targets));
            target = std::move(group);
          }
          lambda_exprt lambda{variables, std::move(target)};
          lambda.add_source_location() = location_of(argument);
          contract_type.c_assigns().push_back(std::move(lambda));
        };
        if(pointer.is_nil())
        {
          failed = true;
          continue;
        }
        if(is_go_slice(pointer.type()) && !has_subexpr(pointer, ID_side_effect))
        {
          // Assigns(s) for a slice s: its elements, s[0] to s[len(s)-1]
          // (__CPROVER_object_upto of DFCC).
          const auto &components = to_struct_type(pointer.type()).components();
          const member_exprt data{pointer, components[0]};
          const member_exprt length{pointer, components[1]};
          const auto element_size =
            size_of_expr(to_pointer_type(data.type()).base_type(), ns);
          if(!element_size.has_value())
          {
            unsupported(
              argument, "cprover.Assigns of a slice of this element type");
            failed = true;
            continue;
          }
          const exprt size = mult_exprt{
            typecast_exprt{length, size_type()},
            typecast_exprt::conditional_cast(*element_size, size_type())};
          const symbol_exprt object_upto = object_upto_function();
          add_target(side_effect_expr_function_callt{
            object_upto,
            {typecast_exprt{data, pointer_type(empty_typet{})}, size},
            empty_typet{},
            location_of(argument)});
          continue;
        }
        if(pointer.type().id() != ID_pointer)
        {
          unsupported(
            argument,
            "an argument of cprover.Assigns that is not a pointer or a slice");
          failed = true;
          continue;
        }
        if(has_subexpr(pointer, ID_side_effect))
        {
          unsupported(argument, "a contract clause with side effects");
          failed = true;
          continue;
        }
        add_target(dereference_exprt{pointer});
      }
      continue;
    }
    const bool is_requires = is_contract_clause(statements[i], "Requires");
    state.in_postcondition = !is_requires;
    std::vector<exprt> obligations;
    state.contract_obligations = &obligations;
    exprt condition = convert_expr(go_list(call, "Args").front());
    state.contract_obligations = nullptr;
    state.in_postcondition = false;
    if(condition.is_nil())
    {
      failed = true;
      continue;
    }
    if(has_subexpr(condition, ID_side_effect))
    {
      unsupported(call, "a contract clause with side effects (such as a call)");
      failed = true;
      continue;
    }
    if(
      is_requires && has_subexpr(
                       condition,
                       [](const exprt &e)
                       {
                         return e.id() == ID_symbol &&
                                to_symbol_expr(e).get_identifier() ==
                                  CPROVER_PREFIX "return_value";
                       }))
    {
      unsupported(call, "a result in cprover.Requires");
      failed = true;
      continue;
    }
    // A clause whose evaluation would panic (such as *p == 1 with p nil)
    // does not hold: assumed, it implies its obligations; asserted, they
    // are checked.
    obligations.push_back(as_condition(condition));
    condition = conjunction(obligations);
    lambda_exprt lambda{variables, condition};
    lambda.add_source_location() = location_of(call);
    (is_requires ? contract_type.c_requires() : contract_type.c_ensures())
      .push_back(std::move(lambda));
  }
  state.contract_results.clear();

  if(!failed)
  {
    // Go1.27 §Handling_panics: a function with a contract is entered
    // without a panic in progress and must not end with one.
    lambda_exprt no_panic{variables, not_exprt{panicking()}};
    no_panic.add_source_location() = location_of(body_node);
    contract_type.c_requires().push_back(no_panic);
    contract_type.c_ensures().push_back(no_panic);

    const symbolt &function_symbol = ns.lookup(function);
    symbolt contract{
      "contract::" + id2string(function), contract_type, function_symbol.mode};
    contract.base_name = function_symbol.base_name;
    contract.pretty_name = function_symbol.pretty_name;
    contract.is_property = true;
    contract.module = function_symbol.module;
    contract.location = function_symbol.location;
    symbol_table.insert(std::move(contract));
  }

  irept rest = body_node;
  auto &list = rest.add("List").get_sub();
  list.erase(list.begin(), list.begin() + clauses);
  return rest;
}

void go_convertert::convert_havoc_globals()
{
  state = function_statet{};
  state.function_id = "go::$havoc_globals";
  code_blockt body;
  for(const irep_idt &id : program_package_vars)
  {
    const symbolt &symbol = ns.lookup(id);
    // An arbitrary value of a type with references is one of a shape (see
    // nondet_value: new objects, not shared), not any value: such
    // variables keep their values, which the check then covers only.
    if(contains_reference(symbol.type, ns, false))
    {
      log.warning().source_location = symbol.location;
      log.warning() << "Go front-end: --enforce-contract checks the contract "
                       "only with the value after initialisation of "
                    << symbol.display_name()
                    << ", which has references (pointers, slices, maps, ...)"
                    << messaget::eom;
      continue;
    }
    const exprt value = nondet_value(symbol.type, symbol.location, body);
    if(dropped(value))
      continue;
    code_frontend_assignt assign{symbol.symbol_expr(), value};
    assign.add_source_location() = symbol.location;
    body.add(std::move(assign));
  }
  end_generated_function(body, empty_typet{});
  declare_generated(symbol_table, "go::$havoc_globals", {}, empty_typet{});
  symbol_table.get_writeable_ref("go::$havoc_globals").value = std::move(body);
}

irept go_convertert::convert_loop_contract(
  const irept &body_node,
  exprt::operandst &invariants,
  exprt::operandst &decreases)
{
  const auto &statements = go_list(body_node, "List");
  std::size_t clauses = 0;
  while(clauses < statements.size() &&
        (is_contract_clause(statements[clauses], "Invariant") ||
         is_contract_clause(statements[clauses], "Decreases")))
  {
    ++clauses;
  }
  if(clauses == 0)
    return body_node;

  for(std::size_t i = 0; i < clauses; ++i)
  {
    const irept &call = go_field(statements[i], "X");
    const bool is_invariant = is_contract_clause(statements[i], "Invariant");
    std::vector<exprt> obligations;
    state.contract_obligations = &obligations;
    exprt value = convert_expr(go_list(call, "Args").front());
    state.contract_obligations = nullptr;
    if(value.is_nil())
      continue;
    if(has_subexpr(value, ID_side_effect))
    {
      unsupported(call, "a loop contract clause with side effects");
      continue;
    }
    if(is_invariant)
    {
      // As for the clauses of function contracts: an invariant whose
      // evaluation would panic does not hold.
      obligations.push_back(as_condition(value));
      invariants.push_back(conjunction(obligations));
    }
    else
    {
      if(!obligations.empty())
      {
        unsupported(call, "a measure of cprover.Decreases that may panic");
        continue;
      }
      decreases.push_back(value);
    }
  }

  irept rest = body_node;
  auto &list = rest.add("List").get_sub();
  list.erase(list.begin(), list.begin() + clauses);
  return rest;
}
