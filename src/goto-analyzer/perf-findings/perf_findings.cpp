/*******************************************************************\

Module: Performance findings

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings
///
/// The analysis works on the goto program as produced by goto-cc, per
/// function, without the CPROVER library (so that calls to C library
/// functions stay calls) and before return values are removed. It has three
/// parts:
/// 1. Function summaries (perf_summary.h), bottom-up over the call graph,
///    from the facts about each body (perf_body_facts.h): effects on the
///    caller's memory, traversals, accumulations and cost, in terms of the
///    access paths of the parameters (perf_path.h). Library functions are
///    described by the tables in perf_library.cpp; summaries of other models
///    are read from summary files (perf_summary_io.cpp).
/// 2. Loop footprints (perf_detector.h): for each natural loop, the
///    variables and memory it writes and the calls it makes.
/// 3. Detectors for F1, F2, F4, F7 and F8 (perf_detect_f1.cpp,
///    perf_detect_f2.cpp, perf_detect_f4.cpp, perf_detect_f7.cpp,
///    perf_detect_f8.cpp), which match a pattern and then check its side
///    conditions against the footprint (F8, per function, against the
///    appends with a cache of the model and of the summary files).
/// 4. Size gating (perf_gating.h): each finding is classified by the trip
///    count of its loop and the work per iteration as a large-saving
///    candidate, small, or of unknown size, using the loop bound analysis
///    (bound-analysis/loop_bounds.h) and an input-dependence analysis
///    (perf_input.h).

#include "perf_findings.h"

#include <util/exit_codes.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/options.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include <linking/static_lifetime_init.h>

#include "perf_detector.h"
#include "perf_gating.h"
#include "perf_output.h"
#include "perf_summary.h"
#include "perf_util.h"
#include "perf_visibility.h"

#include <chrono>
#include <functional>
#include <memory>

std::string as_string(perf_evidencet evidence)
{
  switch(evidence)
  {
  case perf_evidencet::PROVEN:
    return "proven";
  case perf_evidencet::BOUNDED:
    return "bounded";
  case perf_evidencet::ASSUMED:
    return "assumed";
  case perf_evidencet::UNKNOWN:
    return "unknown";
  }
  UNREACHABLE;
}

/// \return the global variables that some function of \p goto_model
///   assigns, or whose address it takes
static std::set<irep_idt> modified_globals(const goto_modelt &goto_model)
{
  std::set<irep_idt> result;
  std::function<void(const exprt &)> address_taken = [&](const exprt &e)
  {
    if(e.id() == ID_address_of)
    {
      const exprt &root = perf_lhs_root(to_address_of_expr(e).object());
      if(root.id() == ID_symbol)
        result.insert(to_symbol_expr(root).identifier());
    }
    for(const auto &op : e.operands())
      address_taken(op);
  };
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    // The initialisation of globals does not modify them.
    if(entry.first == INITIALIZE_FUNCTION)
      continue;
    for(const auto &instruction : entry.second.body.instructions)
    {
      const exprt *lhs = instruction.is_assign() ? &instruction.assign_lhs()
                         : instruction.is_function_call()
                           ? &instruction.call_lhs()
                           : nullptr;
      if(lhs != nullptr && perf_lhs_root(*lhs).id() == ID_symbol)
        result.insert(to_symbol_expr(perf_lhs_root(*lhs)).identifier());
      for(const auto &e : perf_read_expressions(instruction))
        address_taken(e);
    }
  }
  return result;
}

/// Collect the field facts of \p goto_model into \p type_facts: the
/// members whose address is taken and the struct types cast to each other.
static void
collect_type_facts(const goto_modelt &goto_model, perf_type_factst &type_facts)
{
  const namespacet ns{goto_model.symbol_table};
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    for(const auto &instruction : entry.second.body.instructions)
    {
      for(const auto &e : perf_read_expressions(instruction))
        type_facts.collect(e, ns);
      if(instruction.is_assign())
      {
        type_facts.collect_assignment(
          instruction.assign_lhs(), instruction.assign_rhs(), ns);
      }
      else if(instruction.is_function_call())
      {
        // Limits copied from a constant table (`memcpy(db->aLimit,
        // aHardLimit, ...)`).
        const std::string callee =
          id2string(perf_callee_name(instruction.call_function()));
        const auto &arguments = instruction.call_arguments();
        if(
          (callee == "memcpy" || callee == "__builtin_memcpy" ||
           callee == "__builtin___memcpy_chk" || callee == "memmove") &&
          arguments.size() >= 2)
        {
          type_facts.collect_copy(arguments[0], arguments[1], ns);
        }
      }
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    if(!entry.second.is_type && entry.second.type.id() != ID_code)
      type_facts.collect(entry.second.value, ns);
  }
}

/// \param options: the command-line options
/// \param interface: the interface of the input file, if it is a shared
///   object
/// \return the header of the summary files to write: the key-value pairs
///   of `--perf-summaries-meta`, and the soname of the input file unless
///   they give one
static perf_summary_headert summary_header(
  const optionst &options,
  const std::optional<perf_elf_interfacet> &interface)
{
  perf_summary_headert header;
  for(const auto &pair : options.get_list_option("perf-summaries-meta"))
  {
    const std::size_t equals = pair.find('=');
    if(equals != std::string::npos)
      header.values[pair.substr(0, equals)] = pair.substr(equals + 1);
  }
  if(interface.has_value() && !interface->soname.empty())
    header.values.emplace("soname", interface->soname);
  return header;
}

int perf_findings(
  const goto_modelt &goto_model,
  const optionst &options,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  const namespacet ns{goto_model.symbol_table};
  const auto start = std::chrono::steady_clock::now();

  perf_summary_databaset database;
  for(const auto &file : options.get_list_option("perf-summaries"))
  {
    if(!database.load(file, log))
      return CPROVER_EXIT_INCORRECT_TASK;
  }
  perf_type_factst type_facts = database.type_facts;
  collect_type_facts(goto_model, type_facts);

  perf_function_pointerst function_pointers;
  function_pointers.collect(goto_model);

  const summariest summaries = perf_compute_summaries(
    goto_model.goto_functions, ns, type_facts, function_pointers, database);
  const auto input_files = options.get_list_option("perf-input-files");
  // The interface of the input file, if it is a shared object (for the
  // header and the interface summary).
  std::optional<perf_elf_interfacet> interface;
  if(
    input_files.size() == 1 && (options.is_set("perf-summaries-out") ||
                                options.is_set("perf-interface-out")))
  {
    interface = perf_read_elf_interface(input_files.front());
  }
  const perf_summary_headert header = summary_header(options, interface);
  const std::set<irep_idt> globals = modified_globals(goto_model);
  // The appends with a cache, by the type of their cache (F8).
  std::set<perf_cached_appendt> cached_appends = database.cached_appends;
  for(const auto &entry : summaries)
  {
    cached_appends.insert(
      entry.second.cached_appends.begin(), entry.second.cached_appends.end());
  }
  if(options.is_set("perf-summaries-out"))
  {
    const std::string file = options.get_option("perf-summaries-out");
    if(!perf_write_summaries(file, summaries, type_facts, header))
    {
      log.error() << "failed to write summary file '" << file << "'"
                  << messaget::eom;
      return CPROVER_EXIT_INTERNAL_ERROR;
    }
  }
  if(options.is_set("perf-interface-out"))
  {
    const std::string file = options.get_option("perf-interface-out");
    if(!interface.has_value())
    {
      log.warning() << "perf-findings: no interface summary: the input is "
                    << "not one ELF shared object" << messaget::eom;
    }
    else
    {
      perf_interface_statisticst written;
      if(!perf_write_interface_summaries(
           file,
           summaries,
           type_facts,
           interface->functions,
           interface->objects,
           interface->aliases,
           ns,
           header,
           written))
      {
        log.error() << "failed to write summary file '" << file << "'"
                    << messaget::eom;
        return CPROVER_EXIT_INTERNAL_ERROR;
      }
      log.status() << "perf-findings: interface summary of " << written.written
                   << " of " << written.exported << " exported functions ("
                   << written.aliased << " under an alias), " << written.tags
                   << " types" << messaget::eom;
    }
  }

  std::vector<perf_findingt> findings;
  std::vector<perf_findingt> dropped;
  perf_statisticst statistics;
  std::unique_ptr<perf_gatingt> gating;
  if(!options.get_bool_option("perf-no-gating"))
  {
    perf_gating_optionst gating_options;
    if(options.is_set("perf-bound-time-budget"))
    {
      gating_options.bound_time_budget =
        std::stod(options.get_option("perf-bound-time-budget"));
    }
    // The visibility of the functions, from the ELF file the model is read
    // from (goto-cc records none in the goto program).
    const auto &files = input_files;
    if(files.size() == 1 && !options.get_bool_option("perf-no-visibility"))
    {
      if(const auto exported = perf_read_exported_functions(files.front()))
      {
        log.status() << "perf-findings: " << exported->functions.size()
                     << " functions exported by " << exported->table << " of "
                     << files.front() << messaget::eom;
        gating_options.exported_functions = exported->functions;
      }
    }
    gating = std::make_unique<perf_gatingt>(
      goto_model, ns, gating_options, message_handler);
  }
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    if(!perf_analysed(entry.second))
    {
      ++statistics.skipped_functions;
      log.warning() << "perf-findings: skipping " << entry.first << " ("
                    << entry.second.body.instructions.size() << " instructions)"
                    << messaget::eom;
      continue;
    }
    // Functions whose code was analysed in another model (a library whose
    // code is copied into this one) are not analysed again.
    const auto summary = summaries.find(entry.first);
    if(
      options.get_bool_option("perf-skip-summarised") &&
      summary != summaries.end() && summary->second.from_file)
    {
      ++statistics.summarised_functions;
      continue;
    }
    ++statistics.functions;
    const auto function_start = std::chrono::steady_clock::now();
    function_contextt context{
      entry.first, entry.second, ns, summaries, type_facts};
    context.modified_globals = &globals;
    context.function_pointers = &function_pointers;
    perf_detectort detector{
      goto_model, context, options, message_handler, findings, dropped};
    detector.gating = gating.get();
    detector.cached_appends = &cached_appends;
    detector();
    statistics.loops += detector.loops;
    statistics.bmc_checks += detector.bmc_checks;
    statistics.bmc_seconds += detector.bmc_seconds;
    statistics.function_seconds.emplace_back(
      std::chrono::duration<double>(
        std::chrono::steady_clock::now() - function_start)
        .count(),
      entry.first);
  }
  statistics.seconds =
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
  if(gating)
  {
    statistics.bound_functions = gating->bound_functions;
    statistics.bound_seconds = gating->bound_seconds;
  }

  log.status() << "perf-findings: " << findings.size() << " findings, "
               << dropped.size() << " dropped candidates, "
               << statistics.functions << " functions, " << statistics.loops
               << " loops, " << statistics.seconds << " s" << messaget::eom;

  return perf_write_reports(
    findings, dropped, std::move(statistics), options, log);
}
