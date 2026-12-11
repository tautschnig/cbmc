/*******************************************************************\

Module: Performance findings: reports

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: text, JSON and SARIF reports

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_OUTPUT_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_OUTPUT_H

#include "perf_findings.h"

#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

class messaget;
class optionst;

/// Run-time statistics of one run of the detectors.
struct perf_statisticst
{
  std::size_t functions = 0;
  /// Functions not analysed because they are too large.
  std::size_t skipped_functions = 0;
  /// Functions not analysed because a summary file has their summary (they
  /// were analysed with another model).
  std::size_t summarised_functions = 0;
  std::size_t loops = 0;
  /// Total analysis time, excluding loading the model.
  double seconds = 0;
  std::size_t bmc_checks = 0;
  double bmc_seconds = 0;
  /// Functions analysed by the loop bound analysis for the size gating, and
  /// the time it took.
  std::size_t bound_functions = 0;
  double bound_seconds = 0;
  /// Analysis time per function.
  std::vector<std::pair<double, irep_idt>> function_seconds;
  /// Summary files read: number, bytes, summaries, seconds.
  std::size_t summary_files = 0;
  std::size_t summary_bytes = 0;
  std::size_t summaries_loaded = 0;
  double load_seconds = 0;
  /// Time to compute the summaries of the model, and to run the detectors
  /// (with the gating).
  double summaries_seconds = 0;
  double detectors_seconds = 0;
  /// Peak resident set size (KB, 0 if not known) after reading the model,
  /// after reading the summary files, after computing the summaries, and
  /// at the end.
  std::size_t peak_rss_kb_model = 0;
  std::size_t peak_rss_kb_loaded = 0;
  std::size_t peak_rss_kb_summarised = 0;
  std::size_t peak_rss_kb_end = 0;
  /// Direct call sites of functions without a body (in the analysed
  /// functions), by how the callee is described: "summary", "alternative"
  /// (a summary of an alternative flavour), "alias" (this model's summary of
  /// the function's internal alias), "rust-table" and "jvm-table" (the
  /// built-in tables of perf_rust.h and perf_jvm.h), "ambiguous" (summaries
  /// of different code), "table" (perf_library.cpp), "builtin", "none".
  std::map<std::string, std::size_t> external_calls;
  /// The critical-section census (perf_critical_sections), if it ran: an
  /// object with `regions` and `statistics`; null otherwise.
  jsont critical_sections;
};

/// Write the reports selected by \p options: SARIF to the file given by
/// `sarif`, JSON (if `json` is set) to the file given by `outfile`, else
/// text on standard output.
/// \param findings: the findings
/// \param dropped: the dropped candidates
/// \param statistics: run-time statistics (for the JSON report)
/// \param options: the command-line options
/// \param log: for error messages
/// \return a CPROVER exit code
int perf_write_reports(
  const std::vector<perf_findingt> &findings,
  const std::vector<perf_findingt> &dropped,
  perf_statisticst statistics,
  const optionst &options,
  messaget &log);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_OUTPUT_H
