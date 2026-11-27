/*******************************************************************\

Module: Performance findings: reports

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: text, JSON and SARIF reports

#include "perf_output.h"

#include <util/exit_codes.h>
#include <util/json.h>
#include <util/message.h>
#include <util/options.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>

/// \return true if \p finding is valid only under assumptions about calls
///   with unknown effects (or its bounded check was inconclusive): such
///   findings are reported separately
static bool is_assumed(const perf_findingt &finding)
{
  return finding.evidence == perf_evidencet::ASSUMED ||
         finding.evidence == perf_evidencet::UNKNOWN;
}

static json_objectt json_location(const source_locationt &location)
{
  json_objectt result;
  if(!location.get_file().empty())
    result["file"] = json_stringt{location.get_file()};
  if(!location.get_line().empty())
    result["line"] = json_numbert{id2string(location.get_line())};
  if(!location.get_working_directory().empty())
    result["workingDirectory"] = json_stringt{location.get_working_directory()};
  return result;
}

static json_objectt json_record(const perf_findingt &record, bool is_dropped)
{
  json_objectt result;
  result["class"] = json_stringt{record.finding_class};
  result["function"] = json_stringt{record.function};
  result["loop"] = json_location(record.loop_location);
  result["site"] = json_location(record.site_location);
  if(!record.callee.empty())
    result["callee"] = json_stringt{record.callee};
  if(!record.operation.empty())
    result["operation"] = json_stringt{record.operation};
  if(is_dropped)
    result["reason"] = json_stringt{record.reason};
  else
  {
    result["size"] = json_stringt{record.size_expression};
    result["fix"] = json_stringt{record.fix};
    result["evidence"] = json_stringt{as_string(record.evidence)};
    result["compilerMayHoist"] = jsont::json_boolean(record.compiler_may_hoist);
  }
  if(!record.notes.empty())
  {
    json_arrayt notes;
    for(const auto &note : record.notes)
      notes.push_back(json_stringt{note});
    result["notes"] = std::move(notes);
  }
  return result;
}

static std::string text_location(const source_locationt &location)
{
  std::string result = id2string(location.get_file());
  if(!location.get_line().empty())
    result += ":" + id2string(location.get_line());
  return result.empty() ? "<unknown>" : result;
}

static const char *class_description(const std::string &finding_class)
{
  if(finding_class == "F1")
    return "Resultless iterations: the loop continues after its result is "
           "fixed";
  if(finding_class == "F2")
    return "Redundant traversal: the loop traverses an object it does not "
           "modify in every iteration";
  return "Quadratic accumulation: each append costs time linear in the size "
         "accumulated so far";
}

static jsont sarif_report(const std::vector<perf_findingt> &findings)
{
  json_arrayt rules;
  for(const char *id : {"F1", "F2", "F4"})
  {
    json_objectt rule;
    rule["id"] = json_stringt{id};
    json_objectt description;
    description["text"] = json_stringt{class_description(id)};
    rule["shortDescription"] = std::move(description);
    rules.push_back(std::move(rule));
  }

  auto physical = [](const source_locationt &location)
  {
    json_objectt artifact;
    artifact["uri"] = json_stringt{location.get_file()};
    json_objectt region;
    if(!location.get_line().empty())
      region["startLine"] = json_numbert{id2string(location.get_line())};
    json_objectt result;
    result["artifactLocation"] = std::move(artifact);
    result["region"] = std::move(region);
    return result;
  };

  json_arrayt results;
  for(const auto &finding : findings)
  {
    json_objectt result;
    result["ruleId"] = json_stringt{finding.finding_class};
    result["level"] = json_stringt{is_assumed(finding) ? "note" : "warning"};
    json_objectt message;
    message["text"] = json_stringt{
      (finding.operation.empty() ? std::string{} : finding.operation + ": ") +
      finding.size_expression + ". Fix: " + finding.fix};
    result["message"] = std::move(message);

    json_objectt location;
    location["physicalLocation"] = physical(finding.site_location);
    json_objectt logical;
    logical["fullyQualifiedName"] = json_stringt{finding.function};
    json_arrayt logical_locations;
    logical_locations.push_back(std::move(logical));
    location["logicalLocations"] = std::move(logical_locations);
    json_arrayt locations;
    locations.push_back(std::move(location));
    result["locations"] = std::move(locations);

    json_objectt loop;
    loop["physicalLocation"] = physical(finding.loop_location);
    json_objectt loop_message;
    loop_message["text"] = json_stringt{"loop"};
    loop["message"] = std::move(loop_message);
    json_arrayt related;
    related.push_back(std::move(loop));
    result["relatedLocations"] = std::move(related);

    json_objectt properties;
    properties["evidence"] = json_stringt{as_string(finding.evidence)};
    properties["compilerMayHoist"] =
      jsont::json_boolean(finding.compiler_may_hoist);
    if(!finding.notes.empty())
    {
      json_arrayt notes;
      for(const auto &note : finding.notes)
        notes.push_back(json_stringt{note});
      properties["notes"] = std::move(notes);
    }
    result["properties"] = std::move(properties);
    results.push_back(std::move(result));
  }

  json_objectt driver;
  driver["name"] = json_stringt{"goto-analyzer --perf-findings"};
  driver["rules"] = std::move(rules);
  json_objectt tool;
  tool["driver"] = std::move(driver);
  json_objectt run;
  run["tool"] = std::move(tool);
  run["results"] = std::move(results);
  json_arrayt runs;
  runs.push_back(std::move(run));

  json_objectt report;
  report["version"] = json_stringt{"2.1.0"};
  report["$schema"] =
    json_stringt{"https://json.schemastore.org/sarif-2.1.0.json"};
  report["runs"] = std::move(runs);
  return std::move(report);
}

/// \return the JSON report: findings, assumed findings, dropped candidates
///   and statistics
static json_objectt json_report(
  const std::vector<perf_findingt> &findings,
  const std::vector<perf_findingt> &dropped,
  perf_statisticst &run)
{
  std::map<std::string, std::size_t> finding_counts;
  std::map<std::string, std::size_t> dropped_counts;
  for(const auto &finding : findings)
    ++finding_counts[finding.finding_class + "/" + as_string(finding.evidence)];
  for(const auto &record : dropped)
    ++dropped_counts[record.finding_class];

  json_objectt report;
  json_arrayt findings_json;
  json_arrayt assumed_json;
  for(const auto &finding : findings)
  {
    (is_assumed(finding) ? assumed_json : findings_json)
      .push_back(json_record(finding, false));
  }
  json_arrayt dropped_json;
  for(const auto &record : dropped)
    dropped_json.push_back(json_record(record, true));

  std::sort(
    run.function_seconds.begin(),
    run.function_seconds.end(),
    [](const auto &a, const auto &b) { return a.first > b.first; });
  json_arrayt slowest;
  for(std::size_t i = 0; i < run.function_seconds.size() && i < 5; ++i)
  {
    json_objectt f;
    f["function"] = json_stringt{run.function_seconds[i].second};
    f["seconds"] = json_numbert{std::to_string(run.function_seconds[i].first)};
    slowest.push_back(std::move(f));
  }
  json_objectt counts;
  for(const auto &c : finding_counts)
    counts[c.first] = json_numbert{std::to_string(c.second)};
  json_objectt dropped_by_class;
  for(const auto &c : dropped_counts)
    dropped_by_class[c.first] = json_numbert{std::to_string(c.second)};

  json_objectt statistics;
  statistics["functions"] = json_numbert{std::to_string(run.functions)};
  statistics["skippedFunctions"] =
    json_numbert{std::to_string(run.skipped_functions)};
  statistics["summarisedFunctions"] =
    json_numbert{std::to_string(run.summarised_functions)};
  statistics["loops"] = json_numbert{std::to_string(run.loops)};
  statistics["seconds"] = json_numbert{std::to_string(run.seconds)};
  statistics["bmcChecks"] = json_numbert{std::to_string(run.bmc_checks)};
  statistics["bmcSeconds"] = json_numbert{std::to_string(run.bmc_seconds)};
  statistics["findings"] = std::move(counts);
  statistics["dropped"] = std::move(dropped_by_class);
  statistics["slowestFunctions"] = std::move(slowest);

  report["findings"] = std::move(findings_json);
  report["assumed"] = std::move(assumed_json);
  report["dropped"] = std::move(dropped_json);
  report["statistics"] = std::move(statistics);
  return report;
}

/// Write the text report of \p findings (and of \p dropped if
/// \p show_dropped) to \p out.
static void text_report(
  const std::vector<perf_findingt> &findings,
  const std::vector<perf_findingt> &dropped,
  bool show_dropped,
  std::ostream &out)
{
  // Findings that hold, then the ones that depend on assumptions.
  std::vector<const perf_findingt *> ordered;
  for(const auto &finding : findings)
  {
    if(!is_assumed(finding))
      ordered.push_back(&finding);
  }
  const std::size_t proven = ordered.size();
  for(const auto &finding : findings)
  {
    if(is_assumed(finding))
      ordered.push_back(&finding);
  }
  for(std::size_t i = 0; i < ordered.size(); ++i)
  {
    const perf_findingt &finding = *ordered[i];
    if(i == proven)
    {
      out << "assumed findings (valid only if the calls named in the notes do "
             "not interfere):\n";
    }
    out << text_location(finding.site_location) << ": " << finding.finding_class
        << " [" << as_string(finding.evidence) << "] in " << finding.function;
    if(!finding.operation.empty())
      out << ": " << finding.operation;
    out << "\n  loop at " << text_location(finding.loop_location)
        << "\n  cost: " << finding.size_expression << "\n  fix: " << finding.fix
        << '\n';
    for(const auto &note : finding.notes)
      out << "  note: " << note << '\n';
    if(finding.compiler_may_hoist)
      out << "  note: an optimising compiler may already do this\n";
  }
  if(show_dropped)
  {
    for(const auto &record : dropped)
    {
      out << text_location(record.site_location) << ": dropped "
          << record.finding_class << " candidate in " << record.function;
      if(!record.operation.empty())
        out << ": " << record.operation;
      out << "\n  reason: " << record.reason << '\n';
    }
  }
}

/// Write \p report to \p file, or to standard output if \p file is empty
/// or "-".
/// \return false if the file cannot be opened
static bool write_json(const jsont &report, const std::string &file)
{
  if(file.empty() || file == "-")
  {
    std::cout << report << '\n';
    return true;
  }
  std::ofstream out{file};
  if(!out)
    return false;
  out << report << '\n';
  return true;
}

int perf_write_reports(
  const std::vector<perf_findingt> &findings,
  const std::vector<perf_findingt> &dropped,
  perf_statisticst statistics,
  const optionst &options,
  messaget &log)
{
  if(options.is_set("sarif"))
  {
    const std::string file = options.get_option("sarif");
    if(!write_json(sarif_report(findings), file))
    {
      log.error() << "failed to open SARIF output '" << file << "'"
                  << messaget::eom;
      return CPROVER_EXIT_INTERNAL_ERROR;
    }
  }

  if(options.get_bool_option("json"))
  {
    const std::string file = options.get_option("outfile");
    if(!write_json(json_report(findings, dropped, statistics), file))
    {
      log.error() << "failed to open JSON output '" << file << "'"
                  << messaget::eom;
      return CPROVER_EXIT_INTERNAL_ERROR;
    }
  }
  else if(!options.is_set("sarif"))
  {
    text_report(
      findings,
      dropped,
      options.get_bool_option("perf-show-dropped"),
      std::cout);
  }
  return CPROVER_EXIT_SUCCESS;
}
