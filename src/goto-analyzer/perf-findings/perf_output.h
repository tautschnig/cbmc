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
