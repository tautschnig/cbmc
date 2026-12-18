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

#include <util/cmdline.h>
#include <util/exception_utils.h>
#include <util/exit_codes.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/options.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include <linking/static_lifetime_init.h>

#include "perf_address_space.h"
#include "perf_critical_sections.h"
#include "perf_detector.h"
#include "perf_gating.h"
#include "perf_jvm.h"
#include "perf_jvm_memory.h"
#include "perf_layout.h"
#include "perf_library.h"
#include "perf_library_ops.h"
#include "perf_memory_facts.h"
#include "perf_memory_probe.h"
#include "perf_output.h"
#include "perf_retention.h"
#include "perf_rust.h"
#include "perf_small_io.h"
#include "perf_summary.h"
#include "perf_util.h"
#include "perf_visibility.h"
#include "perf_whole_input.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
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

/// \return the peak resident set size of this process in KB (`VmHWM` of
///   /proc/self/status), or 0 where that is not available
static std::size_t peak_rss_kb()
{
  std::ifstream in{"/proc/self/status"};
  std::string line;
  while(std::getline(in, line))
  {
    if(line.compare(0, 6, "VmHWM:") == 0)
      return std::strtoul(line.c_str() + 6, nullptr, 10);
  }
  return 0;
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

/// \param name: a function without a body in the model
/// \param summaries: the summaries of the model
/// \param database: the summary files read
/// \param [out] origin: the library of the summary used, if it was read
///   from a summary file
/// \return how calls of \p name are described: "summary", "alternative",
///   "alias", "rust-table", "jvm-table", "ambiguous", "table", "builtin" or
///   "none" (perf_statisticst)
static std::string callee_status(
  const irep_idt &name,
  const summariest &summaries,
  const perf_summary_databaset &database,
  irep_idt &origin)
{
  const auto summary = summaries.find(name);
  if(summary != summaries.end())
  {
    switch(summary->second.source)
    {
    case perf_summary_sourcet::FILE:
      origin = summary->second.origin;
      return summary->second.alternative ? "alternative" : "summary";
    case perf_summary_sourcet::ALIAS:
      return "alias";
    case perf_summary_sourcet::RUST_TABLE:
      return "rust-table";
    case perf_summary_sourcet::JVM_TABLE:
      return "jvm-table";
    case perf_summary_sourcet::MODEL:
      break;
    }
  }
  if(database.lookup(name) == perf_summary_databaset::lookupt::AMBIGUOUS)
    return "ambiguous";
  if(
    perf_library_effects(name).has_value() ||
    perf_library_traversal(name) != nullptr ||
    perf_library_accumulator(name) != nullptr)
  {
    return "table";
  }
  const std::string &s = id2string(name);
  if(
    has_prefix(s, "__builtin_") || has_prefix(s, "__atomic_") ||
    has_prefix(s, "__sync_") || has_prefix(s, "__CPROVER"))
  {
    return "builtin";
  }
  return "none";
}

/// Count the direct calls of functions without a body in \p goto_model by
/// how they are described into \p statistics, and if \p file is not
/// empty, write them by callee to \p file (standard output if it is "-";
/// tab-separated: callee, call sites, status, library, cost class and
/// unknown effects of the summary).
/// \return false if \p file cannot be written
static bool external_calls(
  const goto_modelt &goto_model,
  const summariest &summaries,
  const perf_summary_databaset &database,
  perf_statisticst &statistics,
  const std::string &file)
{
  const auto &function_map = goto_model.goto_functions.function_map;
  std::map<irep_idt, std::size_t> sites;
  for(const auto &entry : function_map)
  {
    if(!entry.second.body_available())
      continue;
    for(const auto &instruction : entry.second.body.instructions)
    {
      if(!instruction.is_function_call())
        continue;
      const irep_idt callee = perf_callee_name(instruction.call_function());
      if(callee.empty())
        continue;
      const auto function = function_map.find(callee);
      if(function == function_map.end() || !function->second.body_available())
        ++sites[callee];
    }
  }
  std::ofstream file_out;
  std::ostream *out = nullptr;
  if(file == "-")
    out = &std::cout;
  else if(!file.empty())
  {
    file_out.open(file);
    if(!file_out)
      return false;
    out = &file_out;
  }
  if(out != nullptr)
    *out << "callee\tsites\tstatus\tlibrary\tcost\teffects_unknown\n";
  for(const auto &entry : sites)
  {
    irep_idt origin;
    const std::string status =
      callee_status(entry.first, summaries, database, origin);
    statistics.external_calls[status] += entry.second;
    if(out == nullptr)
      continue;
    std::string cost;
    std::string unknown;
    const auto summary = summaries.find(entry.first);
    if(summary != summaries.end())
    {
      cost = as_string(summary->second.cost.cost_class);
      unknown = summary->second.effects.unknown ? "1" : "0";
    }
    *out << entry.first << '\t' << entry.second << '\t' << status << '\t'
         << origin << '\t' << cost << '\t' << unknown << '\n';
  }
  return out == nullptr || static_cast<bool>(*out);
}

/// Add the direct callees of the instructions from \p begin to \p last
/// (inclusive) whose summaries were read from summary files, with their
/// libraries, to \p result.
static void add_external_summaries(
  goto_programt::const_targett begin,
  goto_programt::const_targett last,
  const summariest &summaries,
  std::map<irep_idt, irep_idt> &result)
{
  for(auto it = begin;; ++it)
  {
    if(it->is_function_call())
    {
      const irep_idt callee = perf_callee_name(it->call_function());
      const auto summary = summaries.find(callee);
      if(
        summary != summaries.end() &&
        summary->second.source == perf_summary_sourcet::FILE)
      {
        result.emplace(callee, summary->second.origin);
      }
    }
    if(it == last)
      break;
  }
}

/// \return the callees with summaries from summary files that \p finding
///   may rest on: those of the calls in its loop (the loops whose header is
///   at its loop location), or in its function if no loop is there, and its
///   callee
static std::map<irep_idt, irep_idt> external_summaries(
  const perf_findingt &finding,
  const goto_functionst &goto_functions,
  const summariest &summaries)
{
  std::map<irep_idt, irep_idt> result;
  const auto function = goto_functions.function_map.find(finding.function);
  if(
    function == goto_functions.function_map.end() ||
    !function->second.body_available())
  {
    return result;
  }
  const auto &instructions = function->second.body.instructions;
  bool found = false;
  for(auto it = instructions.begin(); it != instructions.end(); ++it)
  {
    if(!it->is_backwards_goto())
      continue;
    const auto head = it->get_target();
    const source_locationt &location = head->source_location();
    if(
      location.get_file() == finding.loop_location.get_file() &&
      location.get_line() == finding.loop_location.get_line())
    {
      found = true;
      add_external_summaries(head, it, summaries, result);
    }
  }
  if(!found)
  {
    add_external_summaries(
      instructions.begin(), std::prev(instructions.end()), summaries, result);
  }
  const auto summary = summaries.find(finding.callee);
  if(
    summary != summaries.end() &&
    summary->second.source == perf_summary_sourcet::FILE)
  {
    result.emplace(finding.callee, summary->second.origin);
  }
  return result;
}

/// \return true if \p function has a call that F9c may report
///   (perf_f9c_candidate)
static bool f9c_candidates(
  const goto_functiont &function,
  const std::set<irep_idt> &removing)
{
  forall_goto_program_instructions(t, function.body)
  {
    if(t->is_function_call() && perf_f9c_candidate(t, removing))
      return true;
  }
  return false;
}

void perf_findings_options(const cmdlinet &cmdline, optionst &options)
{
  if(cmdline.isset("perf-findings"))
  {
    options.set_option("perf-findings", true);
    options.set_option("perf-no-bmc", cmdline.isset("perf-no-bmc"));
    options.set_option("perf-show-dropped", cmdline.isset("perf-show-dropped"));
    options.set_option("perf-no-gating", cmdline.isset("perf-no-gating"));
    options.set_option("perf-show-small", cmdline.isset("perf-show-small"));
    options.set_option(
      "perf-no-visibility", cmdline.isset("perf-no-visibility"));
    options.set_option("perf-recall", cmdline.isset("perf-recall"));
    options.set_option("perf-no-rust", cmdline.isset("perf-no-rust"));
    options.set_option(
      "perf-show-rust-lowering", cmdline.isset("perf-show-rust-lowering"));
    options.set_option("perf-no-jvm", cmdline.isset("perf-no-jvm"));
    options.set_option(
      "perf-show-jvm-lowering", cmdline.isset("perf-show-jvm-lowering"));
    options.set_option(
      "perf-input-files",
      optionst::value_listt{cmdline.args.begin(), cmdline.args.end()});
    if(cmdline.isset("perf-bound-time-budget"))
    {
      options.set_option(
        "perf-bound-time-budget", cmdline.get_value("perf-bound-time-budget"));
    }
    if(cmdline.isset("sarif"))
      options.set_option("sarif", cmdline.get_value("sarif"));
    if(cmdline.isset("perf-summaries"))
    {
      options.set_option(
        "perf-summaries", cmdline.get_comma_separated_values("perf-summaries"));
    }
    if(cmdline.isset("perf-summaries-out"))
    {
      options.set_option(
        "perf-summaries-out", cmdline.get_value("perf-summaries-out"));
    }
    options.set_option(
      "perf-skip-summarised", cmdline.isset("perf-skip-summarised"));
    options.set_option(
      "perf-address-space", cmdline.isset("perf-address-space"));
    options.set_option(
      "perf-address-space-only", cmdline.isset("perf-address-space-only"));
    options.set_option("perf-x1", cmdline.isset("perf-x1"));
    options.set_option("perf-x1-only", cmdline.isset("perf-x1-only"));
    options.set_option("perf-s1", cmdline.isset("perf-s1"));
    options.set_option("perf-s1-only", cmdline.isset("perf-s1-only"));
    options.set_option("perf-f9c-only", cmdline.isset("perf-f9c-only"));
    options.set_option("perf-j1-only", cmdline.isset("perf-j1-only"));
    options.set_option("perf-l", cmdline.isset("perf-l"));
    options.set_option("perf-l-only", cmdline.isset("perf-l-only"));
    options.set_option("perf-rt", cmdline.isset("perf-rt"));
    options.set_option("perf-rt-only", cmdline.isset("perf-rt-only"));
    options.set_option("perf-m1q", cmdline.isset("perf-m1q"));
    options.set_option("perf-m1q-only", cmdline.isset("perf-m1q-only"));
    options.set_option("perf-m1r", cmdline.isset("perf-m1r"));
    options.set_option("perf-m1r-only", cmdline.isset("perf-m1r-only"));
    options.set_option("perf-jm", cmdline.isset("perf-jm"));
    options.set_option("perf-jm-only", cmdline.isset("perf-jm-only"));
    if(cmdline.isset("perf-threaded-clients"))
    {
      options.set_option(
        "perf-threaded-clients", cmdline.get_value("perf-threaded-clients"));
    }
    if(cmdline.isset("perf-summaries-meta"))
    {
      options.set_option(
        "perf-summaries-meta",
        cmdline.get_comma_separated_values("perf-summaries-meta"));
    }
    for(const char *option : {"perf-interface-out", "perf-callee-report"})
    {
      if(cmdline.isset(option))
        options.set_option(option, cmdline.get_value(option));
    }
    options.set_option(
      "perf-critical-sections",
      cmdline.isset("perf-critical-sections") ||
        cmdline.isset("perf-critical-sections-only"));
    options.set_option(
      "perf-critical-sections-only",
      cmdline.isset("perf-critical-sections-only"));
    options.set_option(
      "perf-critical-sections-no-bounds",
      cmdline.isset("perf-critical-sections-no-bounds"));
    if(cmdline.isset("perf-loop-callees"))
    {
      options.set_option(
        "perf-loop-callees", cmdline.get_value("perf-loop-callees"));
    }
    if(cmdline.isset("perf-client-loops"))
    {
      options.set_option(
        "perf-client-loops", cmdline.get_value("perf-client-loops"));
    }
    if(cmdline.isset("perf-memory-probe"))
    {
      options.set_option(
        "perf-memory-probe", cmdline.get_value("perf-memory-probe"));
    }
    if(cmdline.isset("perf-memory-facts"))
    {
      options.set_option(
        "perf-memory-facts", cmdline.get_value("perf-memory-facts"));
    }
    if(cmdline.isset("perf-installed-headers"))
    {
      options.set_option(
        "perf-installed-headers", cmdline.get_value("perf-installed-headers"));
    }
    options.set_option(
      "perf-memory-facts-no-bounds",
      cmdline.isset("perf-memory-facts-no-bounds"));
  }
  else if(cmdline.isset("sarif"))
  {
    throw invalid_command_line_argument_exceptiont(
      "--sarif is only supported with --perf-findings", "--sarif");
  }
  else if(
    cmdline.isset("perf-summaries") || cmdline.isset("perf-summaries-out") ||
    cmdline.isset("perf-skip-summarised") ||
    cmdline.isset("perf-summaries-meta") ||
    cmdline.isset("perf-interface-out") || cmdline.isset("perf-callee-report"))
  {
    throw invalid_command_line_argument_exceptiont(
      "summary files are only supported with --perf-findings",
      cmdline.isset("perf-summaries") ? "--perf-summaries"
                                      : "--perf-summaries-out");
  }
  else if(
    cmdline.isset("perf-critical-sections") ||
    cmdline.isset("perf-critical-sections-only") ||
    cmdline.isset("perf-critical-sections-no-bounds") ||
    cmdline.isset("perf-loop-callees") || cmdline.isset("perf-client-loops"))
  {
    throw invalid_command_line_argument_exceptiont(
      "the critical-section census is only supported with --perf-findings",
      "--perf-critical-sections");
  }
  else if(cmdline.isset("perf-memory-probe"))
  {
    throw invalid_command_line_argument_exceptiont(
      "the memory probe is only supported with --perf-findings",
      "--perf-memory-probe");
  }
  else if(
    cmdline.isset("perf-memory-facts") ||
    cmdline.isset("perf-installed-headers") ||
    cmdline.isset("perf-memory-facts-no-bounds"))
  {
    throw invalid_command_line_argument_exceptiont(
      "the memory facts are only supported with --perf-findings",
      "--perf-memory-facts");
  }
  else
  {
    for(const char *option :
        {"perf-x1-only",
         "perf-s1-only",
         "perf-f9c-only",
         "perf-j1-only",
         "perf-l",
         "perf-l-only",
         "perf-rt-only",
         "perf-m1q",
         "perf-m1q-only",
         "perf-m1r-only",
         "perf-jm",
         "perf-jm-only"})
    {
      if(cmdline.isset(option))
      {
        throw invalid_command_line_argument_exceptiont(
          "detector-only options are only supported with --perf-findings",
          std::string{"--"} + option);
      }
    }
  }
}

void perf_exceptions_to_exits(goto_functionst &goto_functions)
{
  for(auto &entry : goto_functions.function_map)
  {
    goto_programt &body = entry.second.body;
    if(body.instructions.empty())
      continue;
    const auto end = std::prev(body.instructions.end());
    for(auto &instruction : body.instructions)
    {
      if(instruction.is_throw())
      {
        auto labels = instruction.labels;
        instruction = goto_programt::make_goto(
          end, true_exprt{}, instruction.source_location());
        instruction.labels = std::move(labels);
        instruction.labels.push_back(perf_throw_label);
      }
      else if(instruction.is_catch())
        instruction.turn_into_skip();
    }
  }
}

int perf_findings(
  goto_modelt &goto_model,
  const optionst &options,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  const namespacet ns{goto_model.symbol_table};
  const auto start = std::chrono::steady_clock::now();

  std::vector<perf_findingt> findings;
  std::vector<perf_findingt> dropped;
  perf_statisticst statistics;
  statistics.peak_rss_kb_model = peak_rss_kb();

  const bool critical_sections =
    options.get_bool_option("perf-critical-sections");
  // The detector-only options select their classes; several select the
  // findings of each, together with the classes that --perf-address-space,
  // --perf-critical-sections, --perf-x1, --perf-s1, --perf-l, --perf-rt,
  // --perf-m1q, --perf-m1r and --perf-jm add. Without one, the loop detectors
  // run (and J1).
  const bool address_space_only =
    options.get_bool_option("perf-address-space-only");
  const bool critical_sections_only =
    options.get_bool_option("perf-critical-sections-only");
  const bool x1_only = options.get_bool_option("perf-x1-only");
  const bool s1_only = options.get_bool_option("perf-s1-only");
  const bool f9c_only = options.get_bool_option("perf-f9c-only");
  const bool j1_only = options.get_bool_option("perf-j1-only");
  const bool l_only = options.get_bool_option("perf-l-only");
  const bool rt_only = options.get_bool_option("perf-rt-only");
  const bool m1q_only = options.get_bool_option("perf-m1q-only");
  const bool m1r_only = options.get_bool_option("perf-m1r-only");
  const bool jm_only = options.get_bool_option("perf-jm-only");
  const bool loop_detectors = !address_space_only && !critical_sections_only &&
                              !x1_only && !s1_only && !f9c_only && !j1_only &&
                              !l_only && !rt_only && !m1q_only && !m1r_only &&
                              !jm_only;
  const bool m1q = m1q_only || options.get_bool_option("perf-m1q");
  const bool address_space =
    address_space_only || options.get_bool_option("perf-address-space");
  const bool x1 = x1_only || options.get_bool_option("perf-x1");
  const bool s1 = s1_only || options.get_bool_option("perf-s1");
  const bool layout = l_only || options.get_bool_option("perf-l");
  const bool rt = rt_only || options.get_bool_option("perf-rt");
  const bool m1r = m1r_only || options.get_bool_option("perf-m1r");
  // (J-M findings exist only in JVM models)
  const bool jm_selected = jm_only || options.get_bool_option("perf-jm");
  if(critical_sections)
  {
    perf_critical_section_optionst census_options;
    census_options.loop_bounds =
      !options.get_bool_option("perf-critical-sections-no-bounds");
    census_options.loop_callees_file = options.get_option("perf-loop-callees");
    census_options.client_loops_file = options.get_option("perf-client-loops");
    statistics.critical_sections = perf_critical_sections(
      goto_model, census_options, message_handler, findings);
    if(
      critical_sections_only && !address_space && !x1 && !s1 && !f9c_only &&
      !j1_only && !layout && !rt && !m1q && !m1r && !jm_selected)
    {
      const auto end = std::chrono::steady_clock::now();
      statistics.seconds = std::chrono::duration<double>(end - start).count();
      statistics.detectors_seconds = statistics.seconds;
      statistics.peak_rss_kb_end = peak_rss_kb();
      return perf_write_reports(
        findings, dropped, std::move(statistics), options, log);
    }
  }

  perf_summary_databaset database;
  for(const auto &file : options.get_list_option("perf-summaries"))
  {
    if(!database.load(file, log))
      return CPROVER_EXIT_INCORRECT_TASK;
  }
  statistics.summary_files = database.files;
  statistics.summary_bytes = database.bytes;
  statistics.summaries_loaded = database.size();
  statistics.load_seconds = database.seconds;
  statistics.peak_rss_kb_loaded = peak_rss_kb();
  const bool rust_model =
    !options.get_bool_option("perf-no-rust") && perf_is_rust_model(goto_model);
  if(rust_model)
  {
    const auto rust = perf_rust_lower(goto_model, database);
    log.status() << "perf-findings: Rust model: " << rust.accessors
                 << " accessor calls and " << rust.searches
                 << " searches of views rewritten (" << rust.views
                 << " views), " << rust.tail_searches
                 << " searches of suffix views (" << rust.tail_accessors
                 << " accessors), " << rust.specialised_calls
                 << " calls specialised to a variant, " << rust.table_functions
                 << " std functions summarised from the table, "
                 << rust.view_accessors << " view accessors, "
                 << rust.closure_loops << " closure loops ("
                 << rust.closure_calls << " calls), " << rust.counted_loops
                 << " counted for loops, " << rust.devirtualised_calls
                 << " vtable calls devirtualised";
    if(rust.wide_constants != 0)
    {
      log.status() << ", " << rust.wide_constants
                   << " constants wider than their type wrapped";
    }
    log.status() << messaget::eom;
    if(options.get_bool_option("perf-show-rust-lowering"))
    {
      // The rewritten functions of the crate and its dependencies (not
      // those of std).
      const namespacet lowered_ns{goto_model.symbol_table};
      for(const auto &entry : goto_model.goto_functions.function_map)
      {
        const symbolt *symbol = goto_model.symbol_table.lookup(entry.first);
        if(!entry.second.body_available() || symbol == nullptr)
          continue;
        const std::string &file = id2string(
          entry.second.body.instructions.front().source_location().get_file());
        // the crate's and its dependencies' code, not std's
        if(
          file.empty() ||
          file.find("/rustlib/src/rust/library/") != std::string::npos ||
          file.find("/kani/library/") != std::string::npos)
        {
          continue;
        }
        log.status() << symbol->pretty_name << ":\n";
        entry.second.body.output(log.status());
        log.status() << messaget::eom;
      }
      return CPROVER_EXIT_SUCCESS;
    }
  }
  const bool jvm_model = !rust_model &&
                         !options.get_bool_option("perf-no-jvm") &&
                         perf_is_jvm_model(goto_model);
  // The public and protected methods of a JVM model, for the size gating.
  std::set<irep_idt> jvm_exported;
  // J1 findings of calls of JDK bulk operations (perf_jvm_lower)
  std::vector<perf_findingt> jvm_bulk_calls;
  if(jvm_model)
  {
    const auto jvm = perf_jvm_lower(
      goto_model,
      database,
      jvm_exported,
      options.get_bool_option("perf-recall"),
      jvm_bulk_calls);
    log.status() << "perf-findings: JVM model: " << jvm.accessors
                 << " accessor calls rewritten, " << jvm.table_calls
                 << " calls of " << jvm.table_functions << " table operations ("
                 << jvm.resolved_receivers
                 << " receivers resolved from allocations, "
                 << jvm.unresolved_receivers << " unresolved), "
                 << jvm.iterator_loops << " iterator loops counted, "
                 << jvm.concatenations << " concatenations into a variable, "
                 << jvm.direct_calls << " virtual calls resolved, "
                 << jvm.dispatched_calls << " dispatched, " << jvm.opaque_calls
                 << " opaque, " << jvm.platform_functions
                 << " platform methods without a model" << messaget::eom;
    if(options.get_bool_option("perf-show-jvm-lowering"))
    {
      const namespacet lowered_ns{goto_model.symbol_table};
      for(const auto &entry : goto_model.goto_functions.function_map)
      {
        const symbolt *symbol = goto_model.symbol_table.lookup(entry.first);
        if(
          !entry.second.body_available() || symbol == nullptr ||
          symbol->mode != ID_java)
        {
          continue;
        }
        log.status() << symbol->pretty_name << ":\n";
        entry.second.body.output(log.status());
        log.status() << messaget::eom;
      }
      return CPROVER_EXIT_SUCCESS;
    }
  }
  const bool jm = jvm_model && jm_selected;
  perf_type_factst type_facts = database.type_facts;
  collect_type_facts(goto_model, type_facts);

  perf_function_pointerst function_pointers;
  function_pointers.collect(goto_model);

  // the memory-inefficiency probe runs alone
  if(options.is_set("perf-memory-probe"))
  {
    std::optional<std::set<irep_idt>> exported;
    const auto files = options.get_list_option("perf-input-files");
    if(files.size() == 1 && !options.get_bool_option("perf-no-visibility"))
    {
      if(const auto e = perf_read_exported_functions(files.front()))
        exported = e->functions;
    }
    const std::string file = options.get_option("perf-memory-probe");
    if(file == "-")
    {
      perf_memory_probe(
        goto_model, ns, function_pointers, exported, std::cout, log);
    }
    else
    {
      std::ofstream out{file};
      perf_memory_probe(goto_model, ns, function_pointers, exported, out, log);
      if(!out)
      {
        log.error() << "failed to write '" << file << "'" << messaget::eom;
        return CPROVER_EXIT_INTERNAL_ERROR;
      }
    }
    const auto end = std::chrono::steady_clock::now();
    statistics.seconds = std::chrono::duration<double>(end - start).count();
    statistics.detectors_seconds = statistics.seconds;
    statistics.peak_rss_kb_end = peak_rss_kb();
    return perf_write_reports(
      findings, dropped, std::move(statistics), options, log);
  }

  // the memory facts run alone, like the probe
  if(options.is_set("perf-memory-facts"))
  {
    std::optional<std::set<irep_idt>> exported;
    const auto files = options.get_list_option("perf-input-files");
    if(files.size() == 1 && !options.get_bool_option("perf-no-visibility"))
    {
      if(const auto e = perf_read_exported_functions(files.front()))
        exported = e->functions;
    }
    perf_memory_facts_optionst memory_options;
    memory_options.loop_bounds =
      !options.get_bool_option("perf-memory-facts-no-bounds");
    memory_options.client_loops_file = options.get_option("perf-client-loops");
    memory_options.installed_headers =
      options.get_option("perf-installed-headers");
    const perf_memory_factst facts{
      goto_model,
      ns,
      function_pointers,
      database,
      exported,
      memory_options,
      log};
    const std::string file = options.get_option("perf-memory-facts");
    if(file == "-")
      facts.output(std::cout);
    else
    {
      std::ofstream out{file};
      facts.output(out);
      if(!out)
      {
        log.error() << "failed to write '" << file << "'" << messaget::eom;
        return CPROVER_EXIT_INTERNAL_ERROR;
      }
    }
    const auto end = std::chrono::steady_clock::now();
    statistics.seconds = std::chrono::duration<double>(end - start).count();
    statistics.detectors_seconds = statistics.seconds;
    statistics.peak_rss_kb_end = peak_rss_kb();
    return perf_write_reports(
      findings, dropped, std::move(statistics), options, log);
  }

  // P1 (perf_address_space.h), X1 (perf_library_ops.h) and S1
  // (perf_small_io.h): with detector-only options, the loop detectors do not
  // run, and the summaries are only computed for the outputs that need them
  // (summary files, interface summaries, the callee report) and for F9c and
  // J1, which read their facts from them (P1, X1 and S1 do not read them)
  const bool summaries_out = options.is_set("perf-summaries-out");
  const bool interface_out = options.is_set("perf-interface-out");
  const bool compute_summaries = loop_detectors || f9c_only || j1_only || m1q ||
                                 summaries_out || interface_out ||
                                 options.is_set("perf-callee-report");
  const auto summaries_start = std::chrono::steady_clock::now();
  summariest summaries;
  if(compute_summaries)
  {
    summaries = perf_compute_summaries(
      goto_model.goto_functions, ns, type_facts, function_pointers, database);
  }
  if(summaries_out || interface_out)
  {
    perf_address_space_summaries(
      goto_model, ns, function_pointers, database, summaries);
    perf_library_ops_summaries(
      goto_model, ns, function_pointers, database, summaries);
    perf_memory_summaries(
      goto_model, ns, function_pointers, database, summaries);
  }
  statistics.summaries_seconds =
    std::chrono::duration<double>(
      std::chrono::steady_clock::now() - summaries_start)
      .count();
  statistics.peak_rss_kb_summarised = peak_rss_kb();
  const auto input_files = options.get_list_option("perf-input-files");
  // The interface of the input file, if it is a shared object (for the
  // header and the interface summary).
  std::optional<perf_elf_interfacet> interface;
  if(input_files.size() == 1 && (summaries_out || interface_out))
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
  if(summaries_out)
  {
    const std::string file = options.get_option("perf-summaries-out");
    if(!perf_write_summaries(file, summaries, type_facts, header))
    {
      log.error() << "failed to write summary file '" << file << "'"
                  << messaget::eom;
      return CPROVER_EXIT_INTERNAL_ERROR;
    }
  }
  if(interface_out)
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
  // Without the summaries (P1 only), the calls are not counted.
  const bool callees_written =
    !compute_summaries || external_calls(
                            goto_model,
                            summaries,
                            database,
                            statistics,
                            options.get_option("perf-callee-report"));
  if(!callees_written)
  {
    log.error() << "failed to write '"
                << options.get_option("perf-callee-report") << "'"
                << messaget::eom;
    return CPROVER_EXIT_INTERNAL_ERROR;
  }

  const auto detectors_start = std::chrono::steady_clock::now();
  std::unique_ptr<perf_gatingt> gating;
  // (with the loop detectors, S1 has a gating of its own, so that its loops
  // do not use up the time budget of the loop bound analysis that the
  // other classes' findings need)
  std::unique_ptr<perf_gatingt> s1_gating;
  // (and so has M1q, whose findings would otherwise change the size
  // categories of the other classes' findings in the same model)
  std::unique_ptr<perf_gatingt> m1q_gating;
  // (and so has J-M, whose loops are the loops that store items, without
  // the loop bound analysis)
  std::unique_ptr<perf_gatingt> jm_gating;
  std::optional<std::set<irep_idt>> exported;
  if(address_space || x1 || layout || rt || m1r)
  {
    const auto files = options.get_list_option("perf-input-files");
    if(files.size() == 1 && !options.get_bool_option("perf-no-visibility"))
    {
      if(const auto e = perf_read_exported_functions(files.front()))
        exported = e->functions;
    }
  }
  if(x1)
  {
    perf_library_ops_findings(
      goto_model,
      ns,
      function_pointers,
      database,
      exported,
      options.get_option("perf-client-loops"),
      findings,
      dropped,
      log);
  }
  if(layout)
  {
    perf_layout_optionst layout_options;
    layout_options.installed_headers =
      options.get_option("perf-installed-headers");
    layout_options.client_loops_file = options.get_option("perf-client-loops");
    perf_layout_findings(
      goto_model,
      ns,
      function_pointers,
      database,
      exported,
      layout_options,
      findings,
      dropped,
      log);
  }
  if(rt)
  {
    perf_retention_findings(
      goto_model,
      ns,
      function_pointers,
      database,
      exported,
      options.get_option("perf-client-loops"),
      findings,
      dropped,
      log);
  }
  if(m1r)
  {
    perf_whole_input_findings(
      goto_model, ns, exported, jvm_model, rust_model, findings, dropped, log);
  }
  if(address_space)
  {
    perf_address_space_findings(
      goto_model,
      ns,
      function_pointers,
      database,
      exported,
      options.get_option("perf-threaded-clients"),
      findings,
      dropped,
      log);
  }
  if(!loop_detectors && !s1 && !f9c_only && !j1_only && !m1q && !jm)
  {
    if(layout)
      perf_layout_rank(findings);
    if(rt)
      perf_retention_rank(findings);
    if(m1r)
      perf_whole_input_rank(findings);
    // Show Rust and JVM functions by their demangled names, as below (for
    // every class, so that a class's records do not depend on the other
    // classes selected with it).
    for(auto *list : {&findings, &dropped})
    {
      for(auto &finding : *list)
      {
        if(rust_model)
          perf_rust_demangle(finding, ns);
        if(jvm_model)
          perf_jvm_demangle(finding, ns);
      }
    }
    const auto end = std::chrono::steady_clock::now();
    statistics.detectors_seconds =
      std::chrono::duration<double>(end - detectors_start).count();
    statistics.seconds = std::chrono::duration<double>(end - start).count();
    statistics.peak_rss_kb_end = peak_rss_kb();
    log.status() << "perf-findings: " << findings.size() << " findings, "
                 << dropped.size() << " dropped candidates, "
                 << statistics.seconds << " s" << messaget::eom;
    return perf_write_reports(
      findings, dropped, std::move(statistics), options, log);
  }
  if(
    !options.get_bool_option("perf-no-gating") &&
    (loop_detectors || s1 || f9c_only || m1q || jm))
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
    if(jvm_model)
      gating_options.exported_functions = jvm_exported;
    if(loop_detectors || s1 || f9c_only || m1q)
    {
      gating = std::make_unique<perf_gatingt>(
        goto_model, ns, gating_options, message_handler);
    }
    if(s1 && (loop_detectors || f9c_only))
    {
      s1_gating = std::make_unique<perf_gatingt>(
        goto_model, ns, gating_options, message_handler);
    }
    if(m1q && (loop_detectors || f9c_only || s1))
    {
      m1q_gating = std::make_unique<perf_gatingt>(
        goto_model, ns, gating_options, message_handler);
    }
    if(jm)
    {
      // J-M's trip counts come from the exit conditions of the loops only:
      // the input dependence is what decides whether a loop stores items of
      // the input, and the loop bound analysis can take minutes for single
      // functions that no other class gates (464 s for one method of Apache
      // POI 5.5.1, beyond its time budget)
      perf_gating_optionst jm_options = gating_options;
      jm_options.loop_bounds = false;
      jm_gating = std::make_unique<perf_gatingt>(
        goto_model, ns, jm_options, message_handler);
    }
  }
  std::unique_ptr<perf_small_iot> small_io;
  if(s1)
  {
    small_io =
      std::make_unique<perf_small_iot>(goto_model, ns, function_pointers);
  }
  // With --perf-f9c-only (and no loop detectors otherwise), F9c runs only
  // in the functions with a call that it may report, and S1 (with
  // --perf-s1-only or --perf-s1) only in those with a call that it may
  // report (none with the other detector-only options alone).
  // J-M (--perf-jm, --perf-jm-only): the sites that store items, by
  // function; those in loops are reported by the detectors
  std::map<irep_idt, std::vector<perf_jm_candidatet>> jm_candidates;
  if(jm)
  {
    jm_candidates = perf_jvm_memory_candidates(
      goto_model, jvm_exported, options.get_bool_option("perf-recall"));
    std::size_t count = 0;
    for(const auto &entry : jm_candidates)
      count += entry.second.size();
    log.status() << "perf-findings: J-M: " << count << " candidate sites in "
                 << jm_candidates.size() << " functions" << messaget::eom;
  }
  std::set<irep_idt> removing;
  for(const auto &entry : summaries)
  {
    if(!loop_detectors && f9c_only && !entry.second.removals.empty())
      removing.insert(entry.first);
  }
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    const bool s1_function =
      small_io != nullptr &&
      (loop_detectors || small_io->has_candidates(entry.first));
    const bool f9c_function =
      !loop_detectors && f9c_only && f9c_candidates(entry.second, removing);
    const auto jm_entry = jm_candidates.find(entry.first);
    const bool jm_function =
      jm_entry != jm_candidates.end() &&
      std::any_of(
        jm_entry->second.begin(),
        jm_entry->second.end(),
        [](const perf_jm_candidatet &candidate) { return candidate.in_loop; });
    if(!loop_detectors && !s1_function && !f9c_function && !m1q && !jm_function)
      continue;
    if(!perf_analysed(entry.second))
    {
      ++statistics.skipped_functions;
      log.warning() << "perf-findings: skipping " << entry.first << " ("
                    << entry.second.body.instructions.size()
                    << " instructions, alias estimate "
                    << perf_alias_cells(entry.second) << ", dominator estimate "
                    << perf_dominator_cells(entry.second) << ")"
                    << messaget::eom;
      continue;
    }
    if(entry.second.body.instructions.size() > perf_max_function_instructions)
    {
      log.status() << "perf-findings: analysing large function " << entry.first
                   << " (" << entry.second.body.instructions.size()
                   << " instructions, alias estimate "
                   << perf_alias_cells(entry.second) << ", dominator estimate "
                   << perf_dominator_cells(entry.second) << ")"
                   << messaget::eom;
    }
    // Functions whose code was analysed in another model (a library whose
    // code is copied into this one) are not analysed again.
    const auto summary = summaries.find(entry.first);
    if(
      options.get_bool_option("perf-skip-summarised") &&
      summary != summaries.end() && !summary->second.from_model())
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
    detector.s1_gating = s1_gating.get();
    detector.m1q_gating = m1q_gating.get();
    detector.cached_appends = &cached_appends;
    if(s1_function)
      detector.small_io = small_io.get();
    detector.detectors_only = !loop_detectors;
    if(f9c_function)
      detector.f9c_only = &removing;
    detector.m1q = m1q;
    if(jm_function)
    {
      detector.jm_candidates = &jm_entry->second;
      detector.jm_gating = jm_gating.get();
    }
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
  if(jvm_model && (loop_detectors || j1_only))
  {
    // J1: the JDK's bulk operations that repeat a linear search, called or
    // inherited; there is no loop in the model, so the size is not known
    std::vector<perf_findingt> bulk = std::move(jvm_bulk_calls);
    const std::vector<perf_findingt> inherited =
      perf_jvm_inherited_bulk(goto_model, summaries);
    bulk.insert(bulk.end(), inherited.begin(), inherited.end());
    for(auto &finding : bulk)
    {
      if(!options.get_bool_option("perf-no-gating"))
      {
        perf_size_gatet size;
        size.category = perf_size_categoryt::UNKNOWN;
        size.reason =
          "the repetition is in the JDK's implementation: the sizes are "
          "those of the collections the callers pass";
        size.saving = "O(n*m) -> O(n+m)";
        size.trip_count = "the items of one collection (n)";
        size.work = "a linear search of the other (m)";
        finding.size = size;
      }
      findings.push_back(finding);
    }
  }
  if(jm)
  {
    // J-M sites outside loops, in exported methods, that store into a
    // field: once per call (per request)
    for(const auto &entry : jm_candidates)
    {
      for(const auto &candidate : entry.second)
      {
        if(candidate.in_loop || !candidate.exported || !candidate.field)
          continue;
        perf_findingt finding = candidate.record;
        finding.in_loop = false;
        if(!options.get_bool_option("perf-no-gating"))
        {
          perf_size_gatet size;
          size.category = perf_size_categoryt::UNKNOWN;
          size.reason =
            "the item is stored once per call of an exported method: the "
            "items are its calls (per request), the repetition is in the "
            "callers";
          size.saving = "n items x the bytes per item in the cost";
          size.trip_count = "the calls of the method (n)";
          size.work = "one item stored";
          finding.size = size;
        }
        findings.push_back(std::move(finding));
      }
    }
  }
  for(auto &finding : findings)
  {
    finding.external_summaries =
      external_summaries(finding, goto_model.goto_functions, summaries);
  }
  const auto end = std::chrono::steady_clock::now();
  statistics.detectors_seconds =
    std::chrono::duration<double>(end - detectors_start).count();
  statistics.seconds = std::chrono::duration<double>(end - start).count();
  statistics.peak_rss_kb_end = peak_rss_kb();
  if(gating)
  {
    statistics.bound_functions = gating->bound_functions;
    statistics.bound_seconds = gating->bound_seconds;
  }
  if(s1_gating)
  {
    statistics.bound_functions += s1_gating->bound_functions;
    statistics.bound_seconds += s1_gating->bound_seconds;
  }
  if(m1q_gating)
  {
    statistics.bound_functions += m1q_gating->bound_functions;
    statistics.bound_seconds += m1q_gating->bound_seconds;
  }
  if(jm_gating)
  {
    statistics.bound_functions += jm_gating->bound_functions;
    statistics.bound_seconds += jm_gating->bound_seconds;
  }

  if(rust_model)
  {
    // A search per item in std's iterator code (`try_fold` calling a
    // closure that searches) is also reported at the crate's call of the
    // consumer, where perf_rust_lower adds the loop that calls the closure:
    // keep only that one.
    findings.erase(
      std::remove_if(
        findings.begin(),
        findings.end(),
        [](const perf_findingt &finding)
        {
          return finding.finding_class == "F6" &&
                 id2string(finding.site_location.get_file())
                     .find("/rustlib/src/rust/library/") != std::string::npos;
        }),
      findings.end());
    // Show Rust functions by their demangled names.
    for(auto *list : {&findings, &dropped})
    {
      for(auto &finding : *list)
        perf_rust_demangle(finding, ns);
    }
  }

  if(jvm_model)
  {
    // Findings that depend on a Collection or List assumed to be an
    // ArrayList (recall mode only) have low confidence.
    for(auto &finding : findings)
    {
      if(perf_jvm_assumed_list(finding))
      {
        const std::string reason =
          "the receiver's implementation is not known: an ArrayList is "
          "assumed";
        finding.low_confidence = finding.low_confidence.has_value()
                                   ? *finding.low_confidence + "; " + reason
                                   : reason;
      }
    }
    for(auto *list : {&findings, &dropped})
    {
      for(auto &finding : *list)
        perf_jvm_demangle(finding, ns);
    }
  }

  if(layout)
    perf_layout_rank(findings);
  if(rt)
    perf_retention_rank(findings);
  if(m1q)
    perf_m1q_rank(findings);
  if(m1r)
    perf_whole_input_rank(findings);
  if(jm)
  {
    // J-M findings by their score, after the other findings
    for(auto &finding : findings)
    {
      if(finding.finding_class == "J-M")
        perf_jvm_memory_score(finding);
    }
    const auto first = std::stable_partition(
      findings.begin(),
      findings.end(),
      [](const perf_findingt &finding)
      { return finding.finding_class != "J-M"; });
    std::stable_sort(
      first,
      findings.end(),
      [](const perf_findingt &a, const perf_findingt &b)
      { return a.score > b.score; });
    log.status() << "perf-findings: J-M: "
                 << std::distance(first, findings.end()) << " findings"
                 << messaget::eom;
  }

  if(small_io)
  {
    perf_small_io_rank(findings);
    std::size_t s1_findings = 0;
    std::size_t s1_dropped = 0;
    for(const auto &finding : findings)
      s1_findings += finding.finding_class == "S1";
    for(const auto &record : dropped)
      s1_dropped += record.finding_class == "S1";
    log.status() << "perf-findings: small I/O: " << s1_findings
                 << " S1 findings, " << s1_dropped << " dropped"
                 << messaget::eom;
  }

  log.status() << "perf-findings: " << findings.size() << " findings, "
               << dropped.size() << " dropped candidates, "
               << statistics.functions << " functions, " << statistics.loops
               << " loops, " << statistics.seconds << " s" << messaget::eom;

  return perf_write_reports(
    findings, dropped, std::move(statistics), options, log);
}
