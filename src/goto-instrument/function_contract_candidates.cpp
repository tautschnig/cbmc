/*******************************************************************\

Module: Candidate function contracts for Houdini

Author: Kiro

\*******************************************************************/

/// \file
/// Candidate function contracts for Houdini (see
/// function_contract_candidates.h).

#include "function_contract_candidates.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/fresh_symbol.h>
#include <util/message.h>
#include <util/mp_arith.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/replace_symbol.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include <langapi/language_util.h>
#include <linking/static_lifetime_init.h>

#include <map>
#include <set>

namespace
{
bool is_integer(const typet &type)
{
  return type.id() == ID_signedbv || type.id() == ID_unsignedbv;
}

/// A candidate: its text and its condition over the parameters (and the
/// returned value, for a postcondition).
struct candidatet
{
  std::string text;
  symbol_exprt on;
  exprt condition;
};

struct contractt
{
  std::vector<symbol_exprt> parameters;
  std::vector<candidatet> requires_, ensures;
  /// What stands for the returned value in the postconditions.
  symbol_exprt result;
};

class function_candidatest
{
public:
  function_candidatest(
    goto_modelt &goto_model,
    message_handlert &message_handler)
    : goto_model(goto_model), ns(goto_model.symbol_table), log(message_handler)
  {
  }

  void operator()();

private:
  goto_modelt &goto_model;
  const namespacet ns;
  messaget log;
  std::map<irep_idt, contractt> contracts;

  symbol_exprt on(const std::string &text);
  void candidates(const irep_idt &function_id, const goto_functiont &function);
  void assert_preconditions(goto_programt &body);
  void assert_postconditions(const irep_idt &function_id, goto_programt &body);
};

symbol_exprt function_candidatest::on(const std::string &text)
{
  const irep_idt id = CPROVER_PREFIX "candidate$contract" +
                      std::to_string(std::hash<std::string>{}(text));
  if(!goto_model.symbol_table.has_symbol(id))
  {
    symbolt symbol{id, bool_typet{}, ID_C};
    symbol.base_name = id;
    symbol.pretty_name = text;
    symbol.is_static_lifetime = true;
    symbol.is_lvalue = true;
    symbol.value = exprt{ID_nondet};
    goto_model.symbol_table.add(symbol);
  }
  return symbol_exprt{id, bool_typet{}};
}

void function_candidatest::candidates(
  const irep_idt &function_id,
  const goto_functiont &function)
{
  contractt contract{
    {},
    {},
    {},
    symbol_exprt{
      CPROVER_PREFIX "return_value",
      to_code_type(ns.lookup(function_id).type).return_type()}};
  for(const auto &id : function.parameter_identifiers)
  {
    if(!id.empty())
      contract.parameters.push_back(ns.lookup(id).symbol_expr());
  }
  std::set<mp_integer> constants{0};
  for(const auto &instruction : function.body.instructions)
  {
    for(const auto &op : instruction.code().operands())
    {
      op.visit_pre(
        [&](const exprt &e)
        {
          if(e.is_constant() && is_integer(e.type()) && constants.size() < 5)
          {
            const auto value = numeric_cast<mp_integer>(to_constant_expr(e));
            if(value.has_value())
              constants.insert(*value);
          }
        });
    }
  }
  const std::string name = id2string(ns.lookup(function_id).base_name);
  auto add = [&](std::vector<candidatet> &dest, const char *kind, exprt c)
  {
    const std::string text =
      name + " " + kind + " " + from_expr(ns, function_id, c);
    dest.push_back({text, on(text), std::move(c)});
  };
  auto compare_with_constants =
    [&](std::vector<candidatet> &dest, const char *kind, const exprt &x)
  {
    for(const auto &c : constants)
    {
      const constant_exprt value = from_integer(c, x.type());
      if(numeric_cast<mp_integer>(value) != c)
        continue;
      add(dest, kind, binary_relation_exprt{x, ID_ge, value});
      add(dest, kind, binary_relation_exprt{x, ID_le, value});
    }
  };
  const auto &parameters = contract.parameters;
  for(std::size_t i = 0; i < parameters.size(); ++i)
  {
    const symbol_exprt &p = parameters[i];
    if(is_integer(p.type()))
    {
      compare_with_constants(contract.requires_, "requires", p);
      for(std::size_t j = i + 1; j < parameters.size(); ++j)
      {
        if(parameters[j].type() != p.type())
          continue;
        for(const irep_idt &relation : {ID_le, ID_ge, ID_lt, ID_gt})
        {
          add(
            contract.requires_,
            "requires",
            binary_relation_exprt{p, relation, parameters[j]});
        }
      }
    }
    else if(p.type().id() == ID_pointer)
    {
      add(
        contract.requires_,
        "requires",
        notequal_exprt{p, null_pointer_exprt{to_pointer_type(p.type())}});
    }
  }
  const symbol_exprt &r = contract.result;
  if(is_integer(r.type()))
  {
    compare_with_constants(contract.ensures, "ensures", r);
    for(const auto &p : parameters)
    {
      if(p.type() != r.type())
        continue;
      for(const irep_idt &relation : {ID_le, ID_ge, ID_equal})
        add(contract.ensures, "ensures", binary_relation_exprt{r, relation, p});
    }
  }
  else if(r.type().id() == ID_pointer)
  {
    add(
      contract.ensures,
      "ensures",
      notequal_exprt{r, null_pointer_exprt{to_pointer_type(r.type())}});
  }
  if(!contract.requires_.empty() || !contract.ensures.empty())
    contracts.emplace(function_id, std::move(contract));
}

/// Before each call of a function with candidates: its preconditions, of
/// the arguments.
void function_candidatest::assert_preconditions(goto_programt &body)
{
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(!it->is_function_call() || it->call_function().id() != ID_symbol)
      continue;
    const auto found =
      contracts.find(to_symbol_expr(it->call_function()).identifier());
    if(found == contracts.end())
      continue;
    const contractt &contract = found->second;
    if(it->call_arguments().size() != contract.parameters.size())
      continue;
    replace_symbolt arguments;
    for(std::size_t i = 0; i < contract.parameters.size(); ++i)
      arguments.insert(contract.parameters[i], it->call_arguments()[i]);
    goto_programt before;
    for(const auto &candidate : contract.requires_)
    {
      exprt condition = candidate.condition;
      arguments(condition);
      source_locationt location = it->source_location();
      location.set_property_class("candidate");
      location.set_comment("candidate invariant: " + candidate.text);
      before.add(goto_programt::make_assertion(
        or_exprt{not_exprt{candidate.on}, condition}, location));
    }
    const std::size_t n = before.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
  }
}

/// At each return of \p function_id: its postconditions, of the value
/// returned and the parameters' values on entry.
void function_candidatest::assert_postconditions(
  const irep_idt &function_id,
  goto_programt &body)
{
  const auto found = contracts.find(function_id);
  if(found == contracts.end() || found->second.ensures.empty())
    return;
  const contractt &contract = found->second;
  // the parameters' values on entry
  replace_symbolt entry;
  goto_programt saves;
  const source_locationt &location =
    body.instructions.front().source_location();
  for(const auto &p : contract.parameters)
  {
    const symbolt &saved = get_fresh_aux_symbol(
      p.type(),
      id2string(function_id),
      "entry",
      location,
      ID_C,
      goto_model.symbol_table);
    saves.add(goto_programt::make_decl(saved.symbol_expr(), location));
    saves.add(goto_programt::make_assignment(saved.symbol_expr(), p, location));
    entry.insert(p, saved.symbol_expr());
  }
  body.insert_before_swap(body.instructions.begin(), saves);
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(!it->is_set_return_value())
      continue;
    replace_symbolt values{entry};
    values.insert(contract.result, it->return_value());
    goto_programt before;
    for(const auto &candidate : contract.ensures)
    {
      exprt condition = candidate.condition;
      values(condition);
      source_locationt property = it->source_location();
      property.set_property_class("candidate");
      property.set_comment("candidate invariant: " + candidate.text);
      before.add(goto_programt::make_assertion(
        or_exprt{not_exprt{candidate.on}, condition}, property));
    }
    const std::size_t n = before.instructions.size();
    body.insert_before_swap(it, before);
    std::advance(it, n);
  }
}

void function_candidatest::operator()()
{
  auto &functions = goto_model.goto_functions.function_map;
  // (only functions that all calls name: their calls are all checked)
  std::set<irep_idt> address_taken;
  for(const auto &f : functions)
  {
    for(const auto &instruction : f.second.body.instructions)
    {
      for(const auto &op : instruction.code().operands())
      {
        op.visit_pre(
          [&](const exprt &e)
          {
            if(
              e.id() == ID_address_of &&
              to_address_of_expr(e).object().id() == ID_symbol &&
              to_address_of_expr(e).object().type().id() == ID_code)
            {
              address_taken.insert(
                to_symbol_expr(to_address_of_expr(e).object()).identifier());
            }
          });
      }
    }
  }
  for(const auto &f : functions)
  {
    if(
      !f.second.body_available() || f.first == "main" ||
      has_prefix(id2string(f.first), CPROVER_PREFIX) ||
      address_taken.count(f.first) != 0)
    {
      continue;
    }
    candidates(f.first, f.second);
  }
  std::size_t total = 0;
  for(const auto &c : contracts)
    total += c.second.requires_.size() + c.second.ensures.size();
  log.status() << "Function contract candidates: " << total << " of "
               << contracts.size() << " functions" << messaget::eom;
  // the candidates' variables are arbitrary (and assigned, which
  // Houdini looks for)
  const auto init = functions.find(INITIALIZE_FUNCTION);
  if(init != functions.end() && init->second.body_available())
  {
    goto_programt assignments;
    std::set<irep_idt> done;
    for(const auto &c : contracts)
    {
      for(const auto *list : {&c.second.requires_, &c.second.ensures})
      {
        for(const auto &candidate : *list)
        {
          if(!done.insert(candidate.on.identifier()).second)
            continue;
          assignments.add(goto_programt::make_assignment(
            candidate.on, side_effect_expr_nondett{bool_typet{}, {}}, {}));
        }
      }
    }
    goto_programt &body = init->second.body;
    auto end = std::prev(body.instructions.end());
    body.destructive_insert(end, assignments);
    body.update();
  }
  for(auto &f : functions)
  {
    if(
      !f.second.body_available() ||
      has_prefix(id2string(f.first), CPROVER_PREFIX))
    {
      continue;
    }
    assert_preconditions(f.second.body);
    assert_postconditions(f.first, f.second.body);
    f.second.body.update();
  }
}
} // namespace

void add_function_contract_candidates(
  goto_modelt &goto_model,
  message_handlert &message_handler)
{
  function_candidatest{goto_model, message_handler}();
}
