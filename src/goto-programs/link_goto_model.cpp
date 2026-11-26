/*******************************************************************\

Module: Link Goto Programs

Author: Michael Tautschnig, Daniel Kroening

\*******************************************************************/

/// \file
/// Link Goto Programs

#include "link_goto_model.h"
#include <linking/linking_class.h>

#include <util/message.h>
#include <util/rename_symbol.h>
#include <util/std_code.h>
#include <util/symbol.h>

#include <linking/symbol_alias.h>

#include "goto_model.h"

#include <unordered_set>

static void rename_symbols_in_function(
  goto_functionst::goto_functiont &function,
  const rename_symbolt &rename_symbol)
{
  for(auto &identifier : function.parameter_identifiers)
  {
    auto entry = rename_symbol.expr_map.find(identifier);
    if(entry != rename_symbol.expr_map.end())
      identifier = entry->second;
  }

  for(auto &instruction : function.body.instructions)
  {
    rename_symbol(instruction.code_nonconst());

    if(instruction.has_condition())
      rename_symbol(instruction.condition_nonconst());
  }
}

/// Rename the symbols of the goto model being linked in \p function, as
/// \p linking renamed them in its symbol table.
static void rename_new_symbols_in_function(
  goto_functionst::goto_functiont &function,
  const linkingt &linking)
{
  rename_symbols_in_function(function, linking.rename_new_symbol);

  for(auto &instruction : function.body.instructions)
  {
    linking.restore_inline_definition_addresses(instruction.code_nonconst());

    if(instruction.has_condition())
    {
      linking.restore_inline_definition_addresses(
        instruction.condition_nonconst());
    }
  }
}

/// Link a set of goto functions, considering weak symbols
/// and symbol renaming
static bool link_functions(
  symbol_tablet &dest_symbol_table,
  goto_functionst &dest_functions,
  const symbol_tablet &src_symbol_table,
  goto_functionst &src_functions,
  const linkingt &linking,
  const std::unordered_set<irep_idt> &weak_symbols)
{
  const rename_symbolt &rename_dest_symbol = linking.rename_main_symbol;
  const rename_symbolt &rename_src_symbol = linking.rename_new_symbol;

  namespacet ns(dest_symbol_table);
  namespacet src_ns(src_symbol_table);

  // rename existing functions if linking requires us to do so
  for(const auto &rename_entry : rename_dest_symbol.expr_map)
  {
    auto fn_candidate = dest_functions.function_map.find(rename_entry.first);
    if(fn_candidate == dest_functions.function_map.end())
      continue;

    dest_functions.function_map.insert(
      {rename_entry.second, std::move(fn_candidate->second)});
    dest_functions.function_map.erase(fn_candidate);
  }

  // rename symbols in existing functions; this visits every instruction of
  // the program linked so far, so skip it if no symbol of it was renamed
  if(!rename_dest_symbol.empty())
  {
    for(auto &dest_entry : dest_functions.function_map)
      rename_symbols_in_function(dest_entry.second, rename_dest_symbol);
  }

  // drop functions that an object of the same name overrides (see
  // linkingt::object_overrides_function)
  for(auto it = dest_functions.function_map.begin();
      it != dest_functions.function_map.end();)
  {
    const symbolt *symbol = dest_symbol_table.lookup(it->first);
    if(symbol != nullptr && symbol->type.id() != ID_code)
      it = dest_functions.function_map.erase(it);
    else
      ++it;
  }

  // merge functions
  for(auto &gf_entry : src_functions.function_map)
  {
    // the function might have been renamed
    rename_symbolt::expr_mapt::const_iterator e_it =
      rename_src_symbol.expr_map.find(gf_entry.first);

    irep_idt final_id = gf_entry.first;

    if(e_it != rename_src_symbol.expr_map.end())
      final_id=e_it->second;

    // overridden by an object of the same name?
    const symbolt *symbol = dest_symbol_table.lookup(final_id);
    if(symbol != nullptr && symbol->type.id() != ID_code)
      continue;

    // already there?
    goto_functionst::function_mapt::iterator dest_f_it=
      dest_functions.function_map.find(final_id);

    goto_functionst::goto_functiont &src_func = gf_entry.second;
    if(dest_f_it==dest_functions.function_map.end()) // not there yet
    {
      rename_new_symbols_in_function(src_func, linking);
      dest_functions.function_map.emplace(final_id, std::move(src_func));
    }
    else // collision!
    {
      goto_functionst::goto_functiont &in_dest_symbol_table = dest_f_it->second;

      if(in_dest_symbol_table.body.instructions.empty() ||
         weak_symbols.find(final_id)!=weak_symbols.end())
      {
        // the one with body wins!
        rename_new_symbols_in_function(src_func, linking);

        in_dest_symbol_table.body.swap(src_func.body);
        in_dest_symbol_table.parameter_identifiers.swap(
          src_func.parameter_identifiers);
      }
      else if(
        src_func.body.instructions.empty() ||
        src_ns.lookup(gf_entry.first).is_weak)
      {
        // just keep the old one in dest
      }
      else if(to_code_type(ns.lookup(final_id).type).get_inlined())
      {
        // ok, we silently ignore
      }
    }
  }

  return false;
}

std::optional<replace_symbolt::expr_mapt> link_goto_model(
  goto_modelt &dest,
  goto_modelt &&src,
  message_handlert &message_handler)
{
  std::unordered_set<irep_idt> weak_symbols;

  for(const auto &symbol_pair : dest.symbol_table.symbols)
  {
    if(symbol_pair.second.is_weak)
      weak_symbols.insert(symbol_pair.first);
  }

  linkingt linking(dest.symbol_table, message_handler);

  if(linking.link(src.symbol_table))
  {
    messaget log{message_handler};
    log.error() << "typechecking main failed" << messaget::eom;
    return {};
  }

  if(link_functions(
       dest.symbol_table,
       dest.goto_functions,
       src.symbol_table,
       src.goto_functions,
       linking,
       weak_symbols))
  {
    messaget log{message_handler};
    log.error() << "linking failed" << messaget::eom;
    return {};
  }

  return linking.object_type_updates.get_expr_map();
}

void apply_aliases(goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  rename_symbolt alias_application;

  for(const auto &symbol_pair : goto_model.symbol_table.symbols)
  {
    if(is_alias(symbol_pair.second))
    {
      const irep_idt target = alias_target(symbol_pair.second, ns);
      if(!target.empty())
        alias_application.insert_expr(symbol_pair.first, target);
    }
  }

  if(alias_application.expr_map.empty())
    return;

  for(auto &gf_entry : goto_model.goto_functions.function_map)
    rename_symbols_in_function(gf_entry.second, alias_application);

  // function bodies not yet converted, and initializers
  for(auto it = goto_model.symbol_table.begin();
      it != goto_model.symbol_table.end();
      ++it)
  {
    if(
      !it->second.is_type && !it->second.is_macro &&
      it->second.value.is_not_nil())
    {
      alias_application(it.get_writeable_symbol().value);
    }
  }
}

void finalize_linking(
  goto_modelt &dest,
  const replace_symbolt::expr_mapt &type_updates)
{
  casting_replace_symbolt object_type_updates;
  object_type_updates.get_expr_map().insert(
    type_updates.begin(), type_updates.end());

  goto_functionst &dest_functions = dest.goto_functions;

  apply_aliases(dest);

  if(!object_type_updates.empty())
  {
    for(auto &gf_entry : dest_functions.function_map)
    {
      goto_programt &body = gf_entry.second.body;
      bool body_changed = false;

      for(auto it = body.instructions.begin(); it != body.instructions.end();
          ++it)
      {
        goto_programt::instructiont &instruction = *it;

        if(instruction.is_function_call())
        {
          const code_typet declared_type =
            to_code_type(instruction.call_function().type());
          const bool changed =
            !object_type_updates.replace(instruction.call_function());
          const code_typet &linked_type =
            to_code_type(instruction.call_function().type());
          if(instruction.call_lhs().is_not_nil())
          {
            object_type_updates(instruction.call_lhs());
            const typet &return_type = linked_type.return_type();
            if(changed && return_type.id() == ID_empty)
            {
              // The function was declared with a non-void return type where
              // this call is, but is defined to return void: the value is
              // nondeterministic.
              exprt lhs = instruction.call_lhs();
              instruction.call_lhs().make_nil();
              const source_locationt &source_location =
                instruction.source_location();
              side_effect_expr_nondett nondet{lhs.type(), source_location};
              it = body.insert_after(
                it,
                goto_programt::make_assignment(
                  std::move(lhs), std::move(nondet), source_location));
              body_changed = true;
            }
            else if(changed && instruction.call_lhs().type() != return_type)
            {
              auto reinterpreted = reinterpret_call_result(
                declared_type, instruction.call_lhs(), return_type);
              if(reinterpreted.has_value())
                instruction.call_lhs() = std::move(*reinterpreted);
              else
              {
                instruction.call_lhs() =
                  typecast_exprt{instruction.call_lhs(), return_type};
              }
            }
          }
          // the arguments, too, may refer to objects whose types changed
          exprt::operandst &arguments = instruction.call_arguments();
          for(std::size_t i = 0; i < arguments.size(); ++i)
          {
            object_type_updates(arguments[i]);
            if(!changed)
              continue;
            if(
              auto reinterpreted = reinterpret_call_argument(
                declared_type, linked_type, i, arguments[i]))
            {
              arguments[i] = std::move(*reinterpreted);
            }
          }
        }
        else
        {
          instruction.transform([&object_type_updates](exprt expr) {
            const bool changed = !object_type_updates.replace(expr);
            return changed ? std::optional<exprt>{expr} : std::nullopt;
          });
        }
      }

      if(body_changed)
        body.update();
    }
  }
}
