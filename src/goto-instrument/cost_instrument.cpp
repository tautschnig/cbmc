/*******************************************************************\

Module: Cost instrumentation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Cost instrumentation

#include "cost_instrument.h"

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/cmdline.h>
#include <util/exception_utils.h>
#include <util/message.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_utils.h>

#include <goto-programs/goto_model.h>

#include <linking/static_lifetime_init.h>

#include "cost_library_summaries.h"

#include <map>
#include <optional>
#include <set>
#include <vector>

#define COST_PREFIX CPROVER_PREFIX "cost_"

cost_instrument_optionst
cost_instrument_options_from_cmdline(const cmdlinet &cmdline)
{
  cost_instrument_optionst options;

  if(cmdline.isset("cost-steps"))
  {
    options.steps_at_back_edges = false;
    options.steps_at_function_entries = false;
    for(const auto &point :
        split_string(cmdline.get_value("cost-steps"), ',', true, true))
    {
      if(point == "back-edges")
        options.steps_at_back_edges = true;
      else if(point == "function-entries")
        options.steps_at_function_entries = true;
      else if(point != "none")
      {
        throw invalid_command_line_argument_exceptiont{
          "unknown program point '" + point + "'",
          "--cost-steps",
          "back-edges, function-entries, none"};
      }
    }
  }

  options.per_loop_counters = cmdline.isset("cost-loop-counters");

  for(const auto &bound : cmdline.get_values("cost-assert"))
  {
    const auto colon = bound.rfind(':');
    const std::string value =
      colon == std::string::npos ? std::string{} : bound.substr(colon + 1);
    if(
      colon == std::string::npos || colon == 0 || value.empty() ||
      value.find_first_not_of("0123456789") != std::string::npos)
    {
      throw invalid_command_line_argument_exceptiont{
        "expected <counter>:<bound> with a non-negative decimal bound",
        "--cost-assert",
        "steps:100"};
    }
    options.bounds.emplace_back(bound.substr(0, colon), string2integer(value));
  }

  return options;
}

namespace
{
/// Adds ghost cost counters to a goto model, see cost_instrument.
class cost_instrumentert
{
public:
  /// \param goto_model: the model to instrument
  /// \param options: configuration
  /// \param message_handler: for status and warning messages
  cost_instrumentert(
    goto_modelt &goto_model,
    const cost_instrument_optionst &options,
    message_handlert &message_handler);

  /// Instrument all functions.
  void operator()();

protected:
  goto_modelt &goto_model;
  const cost_instrument_optionst &options;
  messaget log;

  const unsignedbv_typet counter_type{64};
  symbol_exprt steps;
  symbol_exprt allocated_bytes;
  symbol_exprt live_bytes;
  symbol_exprt peak_live_bytes;
  symbol_exprt unknown_calls;

  /// Symbol identifiers of bounded counters, with their bounds (each bound
  /// gives one assertion).
  std::map<irep_idt, std::set<mp_integer>> bounds;
  /// Symbol identifiers of the per-loop counters that were created.
  std::set<irep_idt> loop_counters;
  /// The helper function implementing library_cost_shapet::STRING_LENGTHS,
  /// created on first use.
  std::optional<symbol_exprt> string_length_function;

  /// Create (or re-use a declaration of) a counter with static lifetime.
  /// \param identifier: symbol name of the counter
  /// \return the counter
  symbol_exprt add_counter(const irep_idt &identifier);

  /// \param source_location: the location of the instrumented instruction
  /// \return \p source_location with pragmas that disable all automatic
  ///   checks
  static source_locationt
  ghost_location(const source_locationt &source_location);

  /// Append `counter = value` to \p dest, followed by the bound check of
  /// \p counter, if any.
  /// \param dest: program to append to
  /// \param counter: the counter to update
  /// \param value: the new value
  /// \param source_location: location of the update
  void add_update(
    goto_programt &dest,
    const symbol_exprt &counter,
    const exprt &value,
    const source_locationt &source_location) const;

  /// Append `counter += amount` to \p dest, saturating at the maximum value
  /// unless \p amount is a constant.
  /// \param dest: program to append to
  /// \param counter: the counter to update
  /// \param amount: amount to add, of any unsigned integer type
  /// \param source_location: location of the update
  void add_increment(
    goto_programt &dest,
    const symbol_exprt &counter,
    const exprt &amount,
    const source_locationt &source_location) const;

  /// Append `if(condition) counter += 1` to \p dest.
  /// \param dest: program to append to
  /// \param counter: the counter to update
  /// \param condition: guard of the increment
  /// \param source_location: location of the update
  void add_conditional_increment(
    goto_programt &dest,
    const symbol_exprt &counter,
    const exprt &condition,
    const source_locationt &source_location) const;

  /// \param value: an unsigned integer expression
  /// \return \p value cast to the counter type
  exprt to_counter_type(const exprt &value) const;

  /// \param value: expression of counter type
  /// \return the number of bits needed to represent \p value, i.e.,
  ///   `floor(log2(value)) + 1`, or zero if \p value is zero
  exprt bit_width(const exprt &value) const;

  /// Instrument one function.
  /// \param function_id: name of the function
  /// \param goto_function: the function to instrument
  void instrument_function(
    const irep_idt &function_id,
    goto_functiont &goto_function);

  /// Append the counter updates for `lhs = __CPROVER_allocate(size, zero)`.
  /// \param dest: program to append to
  /// \param allocate: the allocate side effect
  /// \param source_location: location of the allocation
  void add_allocation(
    goto_programt &dest,
    const side_effect_exprt &allocate,
    const source_locationt &source_location) const;

  /// Append the counter updates for `__CPROVER_deallocate(pointer)`.
  /// \param dest: program to append to
  /// \param pointer: the pointer being deallocated
  /// \param source_location: location of the deallocation
  void add_deallocation(
    goto_programt &dest,
    const exprt &pointer,
    const source_locationt &source_location) const;

  /// Append the cost of a call to a library function as described by
  /// \p summary.
  /// \param dest: program to append to
  /// \param function_id: name of the called function
  /// \param summary: the cost summary of the called function
  /// \param arguments: the call arguments
  /// \param source_location: location of the call
  void add_library_cost(
    goto_programt &dest,
    const irep_idt &function_id,
    const library_cost_summaryt &summary,
    const exprt::operandst &arguments,
    const source_locationt &source_location);

  /// \return the helper function `__CPROVER_cost_string_length(char *s)`,
  ///   which adds `strlen(s) + 1` (limited to the bounds of the object that
  ///   `s` points to) to the steps counter
  const symbol_exprt &get_string_length_function();

  /// \param function_id: name of a function
  /// \return true if calls to \p function_id are known to have constant
  ///   cost even though the function has no body
  static bool is_constant_cost_without_body(const irep_idt &function_id);

  /// Translate a counter name as used in cost_instrument_optionst::bounds
  /// into a symbol identifier.
  /// \param name: the counter name
  /// \return the symbol identifier
  static irep_idt counter_identifier(const std::string &name);
};

cost_instrumentert::cost_instrumentert(
  goto_modelt &goto_model,
  const cost_instrument_optionst &options,
  message_handlert &message_handler)
  : goto_model(goto_model),
    options(options),
    log(message_handler),
    steps(add_counter(COST_PREFIX "steps")),
    allocated_bytes(add_counter(COST_PREFIX "allocated_bytes")),
    live_bytes(add_counter(COST_PREFIX "live_bytes")),
    peak_live_bytes(add_counter(COST_PREFIX "peak_live_bytes")),
    unknown_calls(add_counter(COST_PREFIX "unknown_calls"))
{
  for(const auto &bound : options.bounds)
    bounds[counter_identifier(bound.first)].insert(bound.second);
}

irep_idt cost_instrumentert::counter_identifier(const std::string &name)
{
  if(name == "steps")
    return COST_PREFIX "steps";
  else if(name == "allocated-bytes")
    return COST_PREFIX "allocated_bytes";
  else if(name == "live-bytes")
    return COST_PREFIX "live_bytes";
  else if(name == "peak-live-bytes")
    return COST_PREFIX "peak_live_bytes";
  else if(name == "unknown-calls")
    return COST_PREFIX "unknown_calls";
  else if(has_prefix(name, "loop:"))
  {
    std::string loop = name.substr(5);
    const auto dot = loop.rfind('.');
    if(dot != std::string::npos)
    {
      loop[dot] = '_';
      return COST_PREFIX "loop_" + loop;
    }
  }

  throw invalid_command_line_argument_exceptiont{
    "unknown cost counter '" + name + "'",
    "--cost-assert",
    "steps, allocated-bytes, live-bytes, peak-live-bytes, unknown-calls, "
    "loop:<function>.<loop number>"};
}

symbol_exprt cost_instrumentert::add_counter(const irep_idt &identifier)
{
  symbol_table_baset &symbol_table = goto_model.symbol_table;

  if(symbol_table.has_symbol(identifier))
  {
    // The program may declare the counter, e.g., to use it in assertions.
    symbolt &symbol = symbol_table.get_writeable_ref(identifier);
    if(
      symbol.type.id() != ID_unsignedbv ||
      to_unsignedbv_type(symbol.type).get_width() != counter_type.get_width())
    {
      throw invalid_input_exceptiont{
        "cost counter " + id2string(identifier) +
        " must be declared as a 64-bit unsigned integer"};
    }
    symbol.is_static_lifetime = true;
    symbol.is_extern = false;
    symbol.is_lvalue = true;
    symbol.value = from_integer(0, symbol.type);
    return symbol.symbol_expr();
  }

  symbolt symbol{identifier, counter_type, ID_C};
  symbol.base_name = identifier;
  symbol.pretty_name = identifier;
  symbol.is_static_lifetime = true;
  symbol.is_lvalue = true;
  symbol.value = from_integer(0, counter_type);
  symbol_table.insert(symbol);
  return symbol.symbol_expr();
}

source_locationt
cost_instrumentert::ghost_location(const source_locationt &source_location)
{
  // All named checks of goto_check_c.
  static const char *const checks[] = {
    "bounds-check",
    "pointer-check",
    "memory-leak-check",
    "memory-cleanup-check",
    "div-by-zero-check",
    "float-div-by-zero-check",
    "enum-range-check",
    "signed-overflow-check",
    "unsigned-overflow-check",
    "pointer-overflow-check",
    "conversion-check",
    "undefined-shift-check",
    "float-overflow-check",
    "nan-check",
    "pointer-primitive-check"};

  source_locationt result = source_location;
  for(const auto check : checks)
    result.add_pragma("disable:" + std::string{check});
  return result;
}

void cost_instrumentert::add_update(
  goto_programt &dest,
  const symbol_exprt &counter,
  const exprt &value,
  const source_locationt &source_location) const
{
  dest.add(goto_programt::make_assignment(counter, value, source_location));

  const auto counter_bounds = bounds.find(counter.get_identifier());
  if(counter_bounds == bounds.end())
    return;

  for(const auto &bound : counter_bounds->second)
  {
    source_locationt assertion_location = source_location;
    assertion_location.set_property_class("cost-bound");
    assertion_location.set_comment(
      "cost counter " + id2string(counter.get_identifier()) +
      " does not exceed " + integer2string(bound));
    dest.add(goto_programt::make_assertion(
      binary_relation_exprt{
        counter, ID_le, from_integer(bound, counter.type())},
      assertion_location));
  }
}

exprt cost_instrumentert::to_counter_type(const exprt &value) const
{
  return typecast_exprt::conditional_cast(value, counter_type);
}

void cost_instrumentert::add_increment(
  goto_programt &dest,
  const symbol_exprt &counter,
  const exprt &amount,
  const source_locationt &source_location) const
{
  const exprt amount_cast = to_counter_type(amount);
  const plus_exprt sum{counter, amount_cast};
  if(amount_cast.is_constant())
  {
    add_update(dest, counter, sum, source_location);
    return;
  }

  add_update(
    dest,
    counter,
    if_exprt{
      plus_overflow_exprt{counter, amount_cast},
      counter_type.largest_expr(),
      sum},
    source_location);
}

void cost_instrumentert::add_conditional_increment(
  goto_programt &dest,
  const symbol_exprt &counter,
  const exprt &condition,
  const source_locationt &source_location) const
{
  const plus_exprt sum{counter, from_integer(1, counter_type)};
  if(condition.is_true())
    add_update(dest, counter, sum, source_location);
  else
    add_update(
      dest, counter, if_exprt{condition, sum, counter}, source_location);
}

exprt cost_instrumentert::bit_width(const exprt &value) const
{
  return minus_exprt{
    from_integer(counter_type.get_width(), counter_type),
    count_leading_zeros_exprt{value, true, counter_type}};
}

void cost_instrumentert::add_allocation(
  goto_programt &dest,
  const side_effect_exprt &allocate,
  const source_locationt &source_location) const
{
  PRECONDITION(allocate.operands().size() == 2);
  const exprt &size = allocate.operands()[0];
  const exprt zero = simplify_expr(
    typecast_exprt::conditional_cast(allocate.operands()[1], bool_typet{}),
    namespacet{goto_model.symbol_table});

  add_increment(dest, allocated_bytes, size, source_location);
  add_increment(dest, live_bytes, size, source_location);
  add_update(
    dest,
    peak_live_bytes,
    if_exprt{
      binary_relation_exprt{live_bytes, ID_gt, peak_live_bytes},
      live_bytes,
      peak_live_bytes},
    source_location);

  // Zero-initialisation (calloc) takes time linear in the size.
  if(zero.is_false())
    return;
  const exprt amount =
    zero.is_true() ? size : if_exprt{zero, size, from_integer(0, size.type())};
  add_increment(dest, steps, amount, source_location);
}

void cost_instrumentert::add_deallocation(
  goto_programt &dest,
  const exprt &pointer,
  const source_locationt &source_location) const
{
  // Only dynamic objects contribute to the live bytes. Releasing more than
  // is live (which requires a double free) saturates at zero.
  const exprt size = to_counter_type(object_size_exprt{pointer, size_type()});
  add_update(
    dest,
    live_bytes,
    if_exprt{
      is_dynamic_object_exprt{pointer},
      if_exprt{
        binary_relation_exprt{live_bytes, ID_ge, size},
        minus_exprt{live_bytes, size},
        from_integer(0, counter_type)},
      live_bytes},
    source_location);
}

void cost_instrumentert::add_library_cost(
  goto_programt &dest,
  const irep_idt &function_id,
  const library_cost_summaryt &summary,
  const exprt::operandst &arguments,
  const source_locationt &source_location)
{
  for(const auto index : summary.arguments)
  {
    if(index >= arguments.size())
    {
      log.warning() << "call to " << function_id << " with " << arguments.size()
                    << " argument(s) does not match its cost summary, "
                       "counting it as a call of unknown cost"
                    << messaget::eom;
      add_conditional_increment(
        dest, unknown_calls, true_exprt{}, source_location);
      return;
    }
  }

  switch(summary.shape)
  {
  case library_cost_shapet::LINEAR:
    add_increment(
      dest, steps, arguments[summary.arguments[0]], source_location);
    break;

  case library_cost_shapet::N_LOG_N:
  {
    const exprt n = to_counter_type(arguments[summary.arguments[0]]);
    const exprt width = bit_width(n);
    add_increment(
      dest,
      steps,
      if_exprt{
        mult_overflow_exprt{n, width},
        counter_type.largest_expr(),
        mult_exprt{n, width}},
      source_location);
    break;
  }

  case library_cost_shapet::LOGARITHMIC:
    add_increment(
      dest,
      steps,
      bit_width(to_counter_type(arguments[summary.arguments[0]])),
      source_location);
    break;

  case library_cost_shapet::REALLOC_COPY:
  {
    const exprt &pointer = arguments[summary.arguments[0]];
    const exprt old_size =
      to_counter_type(object_size_exprt{pointer, size_type()});
    const exprt new_size = to_counter_type(arguments[summary.arguments[1]]);
    add_increment(
      dest,
      steps,
      if_exprt{
        equal_exprt{
          pointer, null_pointer_exprt{to_pointer_type(pointer.type())}},
        from_integer(0, counter_type),
        if_exprt{
          binary_relation_exprt{old_size, ID_lt, new_size},
          old_size,
          new_size}},
      source_location);
    break;
  }

  case library_cost_shapet::STRING_LENGTHS:
  {
    const symbol_exprt &function = get_string_length_function();
    const typet &parameter_type =
      to_code_type(function.type()).parameters().front().type();
    for(const auto index : summary.arguments)
    {
      dest.add(goto_programt::make_function_call(
        code_function_callt{
          function,
          {typecast_exprt::conditional_cast(arguments[index], parameter_type)}},
        source_location));
    }
    break;
  }
  }
}

const symbol_exprt &cost_instrumentert::get_string_length_function()
{
  if(string_length_function.has_value())
    return *string_length_function;

  const irep_idt function_id = COST_PREFIX "string_length";
  symbol_table_baset &symbol_table = goto_model.symbol_table;
  source_locationt source_location;
  source_location.set_function(function_id);
  source_location = ghost_location(source_location);

  const pointer_typet parameter_type = pointer_type(char_type());
  const irep_idt parameter_id = id2string(function_id) + "::s";
  symbolt parameter_symbol{parameter_id, parameter_type, ID_C};
  parameter_symbol.base_name = "s";
  parameter_symbol.is_parameter = true;
  parameter_symbol.is_lvalue = true;
  parameter_symbol.is_state_var = true;
  parameter_symbol.is_thread_local = true;
  parameter_symbol.is_file_local = true;
  symbol_table.insert(parameter_symbol);

  const irep_idt index_id = id2string(function_id) + "::i";
  symbolt index_symbol{index_id, size_type(), ID_C};
  index_symbol.base_name = "i";
  index_symbol.is_lvalue = true;
  index_symbol.is_state_var = true;
  index_symbol.is_thread_local = true;
  index_symbol.is_file_local = true;
  symbol_table.insert(index_symbol);

  code_typet::parametert parameter{parameter_type};
  parameter.set_identifier(parameter_id);
  parameter.set_base_name("s");
  code_typet function_type{{parameter}, empty_typet{}};

  symbolt function_symbol{function_id, function_type, ID_C};
  function_symbol.base_name = function_id;
  function_symbol.pretty_name = function_id;
  function_symbol.set_compiled();
  symbol_table.insert(function_symbol);

  // i = 0;
  // while(POINTER_OFFSET(s) + i < OBJECT_SIZE(s) && s[i] != 0) ++i;
  // steps += i + 1;
  const symbol_exprt s = parameter_symbol.symbol_expr();
  const symbol_exprt i = index_symbol.symbol_expr();
  goto_programt body;
  body.add(goto_programt::make_decl(i, source_location));
  body.add(goto_programt::make_assignment(
    i, from_integer(0, i.type()), source_location));
  const exprt in_bounds = binary_relation_exprt{
    plus_exprt{
      typecast_exprt{pointer_offset_exprt{s, signed_size_type()}, i.type()}, i},
    ID_lt,
    object_size_exprt{s, i.type()}};
  const exprt not_zero = notequal_exprt{
    dereference_exprt{plus_exprt{s, i}}, from_integer(0, char_type())};
  auto loop_head = body.add(goto_programt::make_incomplete_goto(
    not_exprt{and_exprt{in_bounds, not_zero}}, source_location));
  body.add(goto_programt::make_assignment(
    i, plus_exprt{i, from_integer(1, i.type())}, source_location));
  body.add(goto_programt::make_goto(loop_head, source_location));
  auto loop_exit = body.add(goto_programt::make_skip(source_location));
  loop_head->complete_goto(loop_exit);
  add_increment(
    body, steps, plus_exprt{i, from_integer(1, i.type())}, source_location);
  body.add(goto_programt::make_dead(i, source_location));
  body.add(goto_programt::make_end_function(source_location));

  goto_functiont &goto_function =
    goto_model.goto_functions.function_map[function_id];
  goto_function.set_parameter_identifiers(function_type);
  goto_function.body.swap(body);

  string_length_function = function_symbol.symbol_expr();
  return *string_length_function;
}

bool cost_instrumentert::is_constant_cost_without_body(
  const irep_idt &function_id)
{
  // CPROVER built-ins and nondeterministic input generators.
  return has_prefix(id2string(function_id), CPROVER_PREFIX) ||
         has_prefix(id2string(function_id), "__VERIFIER_nondet") ||
         has_prefix(id2string(function_id), "nondet_");
}

void cost_instrumentert::instrument_function(
  const irep_idt &function_id,
  goto_functiont &goto_function)
{
  const library_cost_summaryt *own_summary =
    find_library_cost_summary(function_id);
  // Steps are not counted in CPROVER internal functions and in models whose
  // cost is replaced by a summary at the call site.
  const bool count_steps =
    !has_prefix(id2string(function_id), CPROVER_PREFIX) &&
    (own_summary == nullptr || !own_summary->replaces_body_cost);
  // __builtin_alloca uses __CPROVER_allocate, but stack memory is not heap
  // memory.
  const bool count_heap = function_id != "__builtin_alloca";

  goto_programt &body = goto_function.body;
  const auto &function_map = goto_model.goto_functions.function_map;

  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    goto_programt before;
    const source_locationt source_location =
      ghost_location(it->source_location());

    if(it->is_backwards_goto() && count_steps)
    {
      if(options.steps_at_back_edges)
        add_conditional_increment(
          before, steps, it->condition(), source_location);
      if(options.per_loop_counters)
      {
        const irep_idt counter_id = COST_PREFIX "loop_" +
                                    id2string(function_id) + "_" +
                                    std::to_string(it->loop_number);
        loop_counters.insert(counter_id);
        add_conditional_increment(
          before, add_counter(counter_id), it->condition(), source_location);
      }
    }
    else if(
      it->is_assign() && it->assign_rhs().id() == ID_side_effect &&
      to_side_effect_expr(it->assign_rhs()).get_statement() == ID_allocate &&
      count_heap)
    {
      add_allocation(
        before, to_side_effect_expr(it->assign_rhs()), source_location);
    }
    else if(it->is_function_call())
    {
      if(it->call_function().id() != ID_symbol)
      {
        add_conditional_increment(
          before, unknown_calls, true_exprt{}, source_location);
      }
      else
      {
        const irep_idt &callee =
          to_symbol_expr(it->call_function()).get_identifier();
        const library_cost_summaryt *summary =
          find_library_cost_summary(callee);
        const auto callee_function = function_map.find(callee);

        if(callee == CPROVER_PREFIX "deallocate")
        {
          if(count_heap && !it->call_arguments().empty())
            add_deallocation(
              before, it->call_arguments().front(), source_location);
        }
        else if(summary != nullptr)
        {
          add_library_cost(
            before, callee, *summary, it->call_arguments(), source_location);
        }
        else if(
          (callee_function == function_map.end() ||
           !callee_function->second.body_available()) &&
          !is_constant_cost_without_body(callee))
        {
          add_conditional_increment(
            before, unknown_calls, true_exprt{}, source_location);
        }
      }
    }

    if(!before.instructions.empty())
    {
      const auto inserted = before.instructions.size();
      body.insert_before_swap(it, before);
      std::advance(it, inserted);
    }
  }

  if(count_steps && options.steps_at_function_entries)
  {
    // Insert after any leading preconditions, which instrument_preconditions
    // only moves to the call sites when they are at the front of the body.
    auto first = body.instructions.begin();
    while(first != body.instructions.end() && !first->is_target() &&
          (first->is_location() || first->is_skip() ||
           (first->is_assert() &&
            first->source_location().get_property_class() == ID_precondition)))
    {
      ++first;
    }
    // Not using insert_before_swap: jumps to the first instruction (a loop
    // head) must not count as function entries.
    goto_programt entry;
    add_conditional_increment(
      entry, steps, true_exprt{}, ghost_location(first->source_location()));
    body.destructive_insert(first, entry);
  }
}

void cost_instrumentert::operator()()
{
  log.status() << "Adding cost instrumentation" << messaget::eom;

  // Loop and target numbers are used below.
  goto_model.goto_functions.update();

  // Collect the function identifiers first: instrumentation may add the
  // string-length helper function, which must not be instrumented.
  std::vector<irep_idt> function_ids;
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(
      entry.second.body_available() && entry.first != INITIALIZE_FUNCTION &&
      entry.first != goto_functionst::entry_point())
    {
      function_ids.push_back(entry.first);
    }
  }

  for(const auto &function_id : function_ids)
  {
    instrument_function(
      function_id, goto_model.goto_functions.function_map.at(function_id));
  }

  for(const auto &bound : options.bounds)
  {
    const irep_idt identifier = counter_identifier(bound.first);
    if(
      has_prefix(bound.first, "loop:") &&
      loop_counters.find(identifier) == loop_counters.end())
    {
      throw invalid_command_line_argument_exceptiont{
        "no counter for loop '" + bound.first.substr(5) +
          "' (is --cost-loop-counters set?)",
        "--cost-assert"};
    }
  }

  if(goto_model.can_produce_function(INITIALIZE_FUNCTION))
    recreate_initialize_function(goto_model, log.get_message_handler());

  goto_model.goto_functions.update();
}
} // namespace

void cost_instrument(
  goto_modelt &goto_model,
  const cost_instrument_optionst &options,
  message_handlert &message_handler)
{
  cost_instrumentert{goto_model, options, message_handler}();
}
