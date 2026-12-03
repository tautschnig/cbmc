/*******************************************************************\

Module: The static data-race analysis as a pre-pass of the data-race
        check

Author: Kiro

\*******************************************************************/

/// \file
/// The static data-race analysis as a pre-pass of the data-race check (see
/// the header).

#include "static_race_prepass.h"

#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/ieee_float.h>
#include <util/json.h>
#include <util/message.h>
#include <util/options.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include "static_race_analysis.h"

/// Whether the option \p name is set to true (also for options whose value
/// is no number).
static bool is_true(const optionst &options, const std::string &name)
{
  const std::string value = options.get_option(name);
  return !value.empty() && value != "0";
}

/// Whether an option enables checks that goto_check_c (or another pass)
/// adds as properties: any option *-check other than those of data races.
static bool check_options(const optionst &options)
{
  const json_objectt all = options.to_json();
  for(const auto &entry : all)
  {
    const std::string &name = entry.first;
    const std::string suffix = "-check";
    if(
      name.size() > suffix.size() &&
      name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0 &&
      name != "data-race-check" && name != "static-race-check" &&
      name != "go-race-check" && name != "thread-modular-race-check" &&
      is_true(options, name))
    {
      return true;
    }
  }
  // contracts (--loop-invariant-candidates without --dfcc sets dfcc and
  // apply-loop-contracts for its candidates only, see
  // static_race_other_properties), error labels, malloc's failure
  // assertions, string abstraction (which adds assertions), coverage goals
  if(
    !options.get_bool_option("dfcc-harness-is-entry") &&
    (is_true(options, "dfcc") || is_true(options, "apply-loop-contracts")))
  {
    return true;
  }
  // (a selection of properties, which may be other ones, and the outputs
  // of the verification of the other properties: a witness, a coverage
  // report)
  if(
    options.get_bool_option("static-race-selected-properties") ||
    !options.get_list_option("property").empty() ||
    !options.get_option("graphml-witness").empty() ||
    !options.get_option("symex-coverage-report").empty() ||
    !options.get_option("write-solver-stats-to").empty())
  {
    return true;
  }
  // (the options that only the configuration records: the deadlock check,
  // malloc's failure assertions)
  if(
    config.ansi_c.deadlock_check || config.ansi_c.malloc_failure_mode ==
                                      configt::ansi_ct::malloc_failure_modet::
                                        malloc_failure_mode_assert_then_assume)
  {
    return true;
  }
  for(const char *option :
      {"enforce-contract",
       "replace-call-with-contract",
       "error-label",
       "malloc-fail-assert",
       "string-abstraction",
       "cover"})
  {
    for(const auto &value : options.get_list_option(option))
    {
      if(!value.empty() && value != "0")
        return true;
    }
  }
  return false;
}

/// Whether \p i is a property that cbmc with \p options keeps (see
/// transform_assertions_assumptions).
static bool
kept_assertion(const goto_programt::instructiont &i, const optionst &options)
{
  if(!i.is_assert())
    return false;
  const source_locationt &l = i.source_location();
  if(l.get_property_class() == "error label")
    return true;
  return l.get_bool("user-provided")
           ? options.get_bool_option("assertions")
           : options.get_bool_option("built-in-assertions");
}

/// Whether \p i enables checks by a pragma (#pragma CPROVER check enable).
static bool enables_checks(const goto_programt::instructiont &i)
{
  for(const auto &pragma : i.source_location().get_pragmas())
  {
    if(id2string(pragma.first).rfind("enable:", 0) == 0)
      return true;
  }
  return false;
}

bool static_race_other_properties(
  const goto_modelt &goto_model,
  const optionst &options)
{
  if(check_options(options))
    return true;
  // (properties that are not in the model yet: the assertions of CBMC's
  // library models, which link_to_library adds after the analysis, and
  // the unwinding assertions, which symex adds; a proof of race freedom
  // checks neither)
  if(
    options.get_bool_option("built-in-assertions") ||
    options.get_bool_option("unwinding-assertions"))
  {
    return true;
  }
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    // (other languages' front ends and passes add properties of their own)
    const symbolt *symbol = goto_model.symbol_table.lookup(f.first);
    if(
      f.second.body_available() &&
      (symbol == nullptr || (symbol->mode != ID_C && symbol->mode != ID_cpp)))
    {
      return true;
    }
    for(const auto &i : f.second.body.instructions)
    {
      if(kept_assertion(i, options) || enables_checks(i))
        return true;
      // (the program's own loop contracts, which DFCC checks with the
      // candidates of --loop-invariant-candidates)
      if(
        i.is_goto() && options.get_bool_option("apply-loop-contracts") &&
        (i.condition().find(ID_C_spec_loop_invariant).is_not_nil() ||
         i.condition().find(ID_C_spec_decreases).is_not_nil() ||
         i.condition().find(ID_C_spec_assigns).is_not_nil()))
      {
        return true;
      }
      // (a call through a function pointer gets a property that it calls
      // one of the possible functions, remove_function_pointers)
      if(
        i.is_function_call() && i.call_function().id() != ID_symbol &&
        options.get_bool_option("built-in-assertions"))
      {
        return true;
      }
      // (lock invariants are properties)
      if(
        i.is_function_call() && i.call_function().id() == ID_symbol &&
        id2string(to_symbol_expr(i.call_function()).identifier())
            .rfind(CPROVER_PREFIX "lock_invariant", 0) == 0)
      {
        return true;
      }
    }
  }
  return false;
}

void static_race_prepass(
  const goto_modelt &goto_model,
  optionst &options,
  message_handlert &message_handler)
{
  if(!options.get_bool_option("static-race-check"))
    return;
  messaget log{message_handler};
  // (options that change the program's semantics after the analysis: the
  // assumptions of the C library's models, the initial values)
  for(const char *option : {"no-assumptions", "nondet-static"})
  {
    const bool set = std::string{option} == "no-assumptions"
                       ? !options.get_bool_option("assumptions")
                       : options.get_bool_option(option);
    if(set)
    {
      log.warning() << "static race analysis: not run with --" << option
                    << messaget::eom;
      return;
    }
  }
  // (the analysis folds constants as rounded to nearest)
  if(config.ansi_c.rounding_mode != ieee_floatt::ROUND_TO_EVEN)
  {
    log.warning() << "static race analysis: not run with a rounding mode "
                     "other than to nearest"
                  << messaget::eom;
    return;
  }
  log.status() << "Static data-race analysis" << messaget::eom;
  if(!static_race_analysis(goto_model, message_handler).race_free)
    return;
  // the data-race properties are discharged
  options.set_option("data-race-check", false);
  options.set_option("thread-modular-race-check", false);
  options.set_option("static-race-proved", true);
  if(static_race_other_properties(goto_model, options))
    return;
  // nothing else to verify: the instrumentation that serves the other
  // properties is not needed
  log.status() << "static race analysis: no other properties" << messaget::eom;
  options.set_option("static-race-only", true);
  for(const char *option :
      {"thread-modular",
       "thread-modular-infer",
       "loop-invariant-candidates",
       "function-contract-candidates",
       "dfcc-harness-is-entry"})
  {
    options.set_option(option, false);
  }
}

void add_static_race_property(goto_modelt &goto_model)
{
  auto found =
    goto_model.goto_functions.function_map.find(goto_functionst::entry_point());
  if(
    found == goto_model.goto_functions.function_map.end() ||
    !found->second.body_available())
  {
    return;
  }
  goto_programt &body = found->second.body;
  source_locationt location;
  location.set_function(goto_functionst::entry_point());
  location.set_property_id(STATIC_RACE_PROPERTY_ID);
  location.set_property_class("data-race");
  location.set_comment("no data race (static analysis)");
  body.insert_before(
    body.instructions.begin(),
    goto_programt::make_assertion(true_exprt{}, location));
  goto_model.goto_functions.update();
}
