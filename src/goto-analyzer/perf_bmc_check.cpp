/*******************************************************************\

Module: Performance findings: bounded checks of side conditions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: bounded checks of side conditions
///
/// The check for "the call returns the same value in two consecutive
/// iterations" works on a copy of the function containing the loop:
/// 1. After the call `r = f(...)`, add `assert(!have || r == previous);
///    previous = r; have = true;`.
/// 2. Before the loop header (on the entry edges only), add `have = false`.
/// 3. When the loop is left, stop (`assume(false)`).
/// 4. At the start of the function, make the traversed pointer point to a
///    fresh zero-terminated array with non-deterministic contents and jump to
///    the loop entry. All other variables are therefore non-deterministic at
///    loop entry, which over-approximates the states in which any iteration
///    can start (up to the bound on the array size).
/// The copy is then checked with symbolic execution, using the CPROVER
/// library models of C library functions.

#include "perf_bmc_check.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/exception_utils.h>
#include <util/message.h>
#include <util/options.h>
#include <util/std_code.h>
#include <util/ui_message.h>

#include <goto-programs/adjust_float_expressions.h>
#include <goto-programs/goto_model.h>
#include <goto-programs/remove_complex.h>
#include <goto-programs/remove_function_pointers.h>
#include <goto-programs/remove_returns.h>
#include <goto-programs/remove_vector.h>
#include <goto-programs/set_properties.h>

#include <ansi-c/cprover_library.h>
#include <ansi-c/goto-conversion/link_to_library.h>
#include <goto-checker/all_properties_verifier.h>
#include <goto-checker/multi_path_symex_checker.h>

#include <cstdint>
#include <iterator>
#include <list>
#include <set>

/// The property class of the assertion added by the check.
static const char property_class[] = "perf-same-result";

/// Add a ghost variable with static lifetime to \p symbol_table.
static symbol_exprt add_ghost(
  symbol_table_baset &symbol_table,
  const std::string &base_name,
  const typet &type)
{
  symbolt symbol{"__perf_check::" + base_name, type, ID_C};
  symbol.base_name = base_name;
  symbol.pretty_name = base_name;
  symbol.is_static_lifetime = true;
  symbol.is_lvalue = true;
  symbol_table.insert(symbol);
  return symbol.symbol_expr();
}

/// Collect \p function and the functions with a body that it calls,
/// transitively.
static void collect_callees(
  const goto_functionst &goto_functions,
  const irep_idt &function,
  std::set<irep_idt> &dest)
{
  if(!dest.insert(function).second)
    return;
  const auto entry = goto_functions.function_map.find(function);
  if(entry == goto_functions.function_map.end())
    return;
  for(const auto &instruction : entry->second.body.instructions)
  {
    if(
      instruction.is_function_call() &&
      instruction.call_function().id() == ID_symbol)
    {
      const irep_idt &callee =
        to_symbol_expr(instruction.call_function()).identifier();
      const auto callee_entry = goto_functions.function_map.find(callee);
      if(
        callee_entry != goto_functions.function_map.end() &&
        callee_entry->second.body_available())
      {
        collect_callees(goto_functions, callee, dest);
      }
    }
  }
}

/// Build the instrumented model for \p query.
/// \param goto_model: the original model
/// \param query: the loop, call and traversed object
/// \param [out] check: the instrumented model
/// \param [out] loop_header: the header of the loop in \p check
/// \param [out] detail: why the model could not be built
/// \return false on success
static bool build_check_model(
  const goto_modelt &goto_model,
  const perf_same_result_queryt &query,
  goto_modelt &check,
  goto_programt::targett &loop_header,
  std::string &detail)
{
  const auto &function_map = goto_model.goto_functions.function_map;
  const auto function_entry = function_map.find(query.function);
  if(function_entry == function_map.end())
  {
    detail = "function not found";
    return true;
  }
  const goto_programt &original = function_entry->second.body;

  const exprt &result = query.call->call_lhs();
  const typet &pointer_type = query.pointer.type();
  if(result.is_nil() || pointer_type.id() != ID_pointer)
  {
    detail = "call result unused or traversed argument not a pointer";
    return true;
  }
  const typet &element_type = to_pointer_type(pointer_type).base_type();
  if(
    element_type.id() != ID_signedbv && element_type.id() != ID_unsignedbv &&
    element_type.id() != ID_c_bool)
  {
    detail = "traversed object is not an array of integers";
    return true;
  }

  check.symbol_table = goto_model.symbol_table;

  // Copy the function and the callees of the checked call.
  std::set<irep_idt> functions{query.function};
  const exprt &callee = query.call->call_function();
  if(callee.id() == ID_symbol)
  {
    collect_callees(
      goto_model.goto_functions,
      to_symbol_expr(callee).identifier(),
      functions);
  }
  for(const auto &entry : function_map)
  {
    goto_functiont &copy = check.goto_functions.function_map[entry.first];
    if(functions.count(entry.first) != 0 && entry.second.body_available())
      copy.copy_from(entry.second);
    else
    {
      // Without a body: non-deterministic result, no side effects.
      copy.parameter_identifiers = entry.second.parameter_identifiers;
    }
  }

  goto_programt &body = check.goto_functions.function_map[query.function].body;
  auto index_of = [&original](goto_programt::const_targett t)
  { return std::distance(original.instructions.begin(), t); };
  auto at = [&body](std::ptrdiff_t index)
  { return std::next(body.instructions.begin(), index); };

  goto_programt::targett header = at(index_of(query.header));
  goto_programt::targett call = at(index_of(query.call));
  std::set<goto_programt::targett, goto_programt::target_less_than> in_loop;
  for(const auto &t : query.body)
    in_loop.insert(at(index_of(t)));
  std::vector<goto_programt::targett> latches;
  for(const auto &t : query.body)
  {
    if(t->is_goto() && t->get_target() == query.header)
      latches.push_back(at(index_of(t)));
  }

  // Ghost state.
  const symbol_exprt previous =
    add_ghost(check.symbol_table, "previous", result.type());
  const symbol_exprt have = add_ghost(check.symbol_table, "have", bool_typet{});
  const array_typet array_type{
    element_type, from_integer(query.object_size, size_type())};
  const symbol_exprt array =
    add_ghost(check.symbol_table, "object", array_type);

  // 1. Compare with the previous iteration after the call.
  source_locationt location = call->source_location();
  location.set_property_class(property_class);
  location.set_comment(
    "call returns the same value in consecutive loop iterations");
  const exprt same = or_exprt{
    not_exprt{have},
    equal_exprt{
      result, typecast_exprt::conditional_cast(previous, result.type())}};
  auto t =
    body.insert_after(call, goto_programt::make_assertion(same, location));
  in_loop.insert(t);
  t = body.insert_after(
    t, goto_programt::make_assignment(previous, result, location));
  in_loop.insert(t);
  t = body.insert_after(
    t, goto_programt::make_assignment(have, true_exprt{}, location));
  in_loop.insert(t);

  // 2. Reset on loop entry. insert_before_swap moves the header's contents
  // into a new node, so that all jumps to the header now reach the reset;
  // back edges are then redirected to the moved header.
  goto_programt::instructiont reset = goto_programt::make_assignment(
    have, false_exprt{}, header->source_location());
  body.insert_before_swap(header, reset);
  const goto_programt::targett moved_header = std::next(header);
  loop_header = moved_header;
  in_loop.erase(header);
  in_loop.insert(moved_header);
  for(auto latch : latches)
  {
    if(latch == header)
      latch = moved_header;
    for(auto &target : latch->targets)
    {
      if(target == header)
        target = moved_header;
    }
  }

  // 3. Stop when the loop is left: the code after the loop is irrelevant
  // and may be large.
  const goto_programt::targett stop = body.insert_before(
    std::prev(body.instructions.end()),
    goto_programt::make_assumption(false_exprt{}, header->source_location()));
  for(const auto &t : in_loop)
  {
    for(auto &target : t->targets)
    {
      if(in_loop.count(target) == 0)
        target = stop;
    }
    const bool falls_through =
      !t->is_goto() || !t->condition().is_true() || t->targets.empty();
    if(
      falls_through && !t->is_end_function() &&
      in_loop.count(std::next(t)) == 0)
    {
      body.insert_after(
        t, goto_programt::make_goto(stop, true_exprt{}, t->source_location()));
    }
  }

  // 4. Fresh object and jump to the loop entry.
  const source_locationt &entry_location =
    body.instructions.front().source_location();
  const auto first = body.instructions.begin();
  const index_exprt last_element{
    array, from_integer(query.object_size - 1, c_index_type())};
  body.insert_before(
    first,
    goto_programt::make_assignment(
      last_element, from_integer(0, element_type), entry_location));
  body.insert_before(
    first,
    goto_programt::make_assignment(
      query.pointer,
      typecast_exprt::conditional_cast(
        address_of_exprt{index_exprt{array, from_integer(0, c_index_type())}},
        pointer_type),
      entry_location));
  body.insert_before(
    first, goto_programt::make_goto(header, true_exprt{}, entry_location));
  body.update();

  // Entry point: call the function with non-deterministic arguments.
  const symbolt &function_symbol =
    check.symbol_table.lookup_ref(query.function);
  const code_typet &code_type = to_code_type(function_symbol.type);
  code_function_callt::argumentst arguments;
  for(const auto &parameter : code_type.parameters())
    arguments.push_back(side_effect_expr_nondett{parameter.type(), {}});

  symbolt start{
    goto_functionst::entry_point(), code_typet{{}, empty_typet{}}, ID_C};
  start.base_name = goto_functionst::entry_point();
  check.symbol_table.insert(start);
  goto_functiont &start_function =
    check.goto_functions.function_map[goto_functionst::entry_point()];
  start_function.body.add(goto_programt::make_function_call(
    code_function_callt{function_symbol.symbol_expr(), arguments},
    entry_location));
  start_function.body.add(goto_programt::make_end_function(entry_location));

  return false;
}

perf_bmc_resultt perf_check_same_result(
  const goto_modelt &goto_model,
  const perf_same_result_queryt &query,
  message_handlert &message_handler,
  std::string &detail)
{
  messaget log{message_handler};
  goto_modelt check;
  try
  {
    goto_programt::targett loop_header;
    if(build_check_model(goto_model, query, check, loop_header, detail))
      return perf_bmc_resultt::INCONCLUSIVE;

    null_message_handlert null_message_handler;
    link_to_library(check, null_message_handler, cprover_c_library_factory);
    remove_function_pointers(null_message_handler, check, false);
    remove_returns(check);
    remove_vector(check);
    remove_complex(check);
    adjust_float_expressions(check);

    // Only the added property is of interest.
    for(auto &entry : check.goto_functions.function_map)
    {
      for(auto &instruction : entry.second.body.instructions)
      {
        if(
          instruction.is_assert() &&
          instruction.source_location().get_property_class() != property_class)
        {
          instruction.turn_into_skip();
        }
      }
    }
    check.goto_functions.update();
    label_properties(check);

    // Two iterations of the loop suffice; loops in library models (strlen)
    // need the global bound.
    std::list<std::string> unwindset;
    for(const auto &instruction :
        check.goto_functions.function_map.at(query.function).body.instructions)
    {
      if(
        instruction.is_backwards_goto() &&
        instruction.get_target() == loop_header)
      {
        unwindset.push_back(
          id2string(query.function) + "." +
          std::to_string(instruction.loop_number) + ":3");
      }
    }

    optionst options;
    options.set_option("built-in-assertions", true);
    options.set_option("propagation", true);
    options.set_option("simplify", true);
    options.set_option("simple-slice", true);
    options.set_option("arrays-uf", "auto");
    options.set_option("depth", UINT32_MAX);
    options.set_option("unwind", std::to_string(query.unwind));
    options.set_option("unwindset", unwindset);
    options.set_option("unwinding-assertions", false);
    options.set_option("partial-loops", false);
    options.set_option("sat-preprocessor", true);

    ui_message_handlert ui_message_handler{null_message_handler};
    all_properties_verifiert<multi_path_symex_checkert> verifier{
      options, ui_message_handler, check};
    (void)verifier();

    for(const auto &property : verifier.get_properties())
    {
      if(
        property.second.pc->source_location().get_property_class() !=
        property_class)
      {
        continue;
      }
      switch(property.second.status)
      {
      case property_statust::PASS:
        detail = "holds";
        return perf_bmc_resultt::HOLDS;
      case property_statust::FAIL:
        detail = "counterexample: the result differs between iterations";
        return perf_bmc_resultt::FAILS;
      case property_statust::NOT_REACHABLE:
        detail = "second iteration not reachable within the bounds";
        return perf_bmc_resultt::INCONCLUSIVE;
      case property_statust::NOT_CHECKED:
      case property_statust::UNKNOWN:
      case property_statust::ERROR:
        break;
      }
    }
    detail = "property not checked";
  }
  catch(const cprover_exception_baset &e)
  {
    detail = "exception: " + e.what();
  }
  catch(const std::exception &e)
  {
    detail = std::string{"exception: "} + e.what();
  }
  catch(const std::string &e)
  {
    detail = "exception: " + e;
  }
  catch(const char *e)
  {
    detail = std::string{"exception: "} + e;
  }
  log.debug() << "perf-findings: bounded check in " << query.function << ": "
              << detail << messaget::eom;
  return perf_bmc_resultt::INCONCLUSIVE;
}
