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
/// 1. Function summaries (perf_summary.h): for every function with a body,
///    its effects on the caller's memory and whether it is a traversal.
///    Library functions are described by the tables in perf_library.cpp.
/// 2. Loop footprints (perf_detector.h): for each natural loop, the
///    variables and memory it writes and the calls it makes.
/// 3. Detectors for F1, F2 and F4 (perf_detect_f1.cpp, perf_detect_f2.cpp,
///    perf_detect_f4.cpp), which match a pattern and then check its side
///    conditions against the footprint.

#include "perf_findings.h"

#include <util/exit_codes.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include <goto-programs/goto_model.h>

#include <linking/static_lifetime_init.h>

#include "perf_detector.h"
#include "perf_output.h"
#include "perf_summary.h"
#include "perf_util.h"

#include <chrono>
#include <functional>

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

int perf_findings(
  const goto_modelt &goto_model,
  const optionst &options,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  const namespacet ns{goto_model.symbol_table};
  const auto start = std::chrono::steady_clock::now();

  const summariest summaries =
    perf_compute_summaries(goto_model.goto_functions, ns);
  const std::set<irep_idt> globals = modified_globals(goto_model);

  std::vector<perf_findingt> findings;
  std::vector<perf_findingt> dropped;
  perf_statisticst statistics;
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
    ++statistics.functions;
    const auto function_start = std::chrono::steady_clock::now();
    function_contextt context{entry.first, entry.second, ns, summaries};
    context.modified_globals = &globals;
    perf_detectort detector{
      goto_model, context, options, message_handler, findings, dropped};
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

  log.status() << "perf-findings: " << findings.size() << " findings, "
               << dropped.size() << " dropped candidates, "
               << statistics.functions << " functions, " << statistics.loops
               << " loops, " << statistics.seconds << " s" << messaget::eom;

  return perf_write_reports(
    findings, dropped, std::move(statistics), options, log);
}
