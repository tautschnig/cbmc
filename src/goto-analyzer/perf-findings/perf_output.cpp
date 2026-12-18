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
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>

/// \return true if \p finding is valid only under assumptions about calls
///   with unknown effects (or its bounded check was inconclusive): such
///   findings are reported separately
static bool is_assumed(const perf_findingt &finding)
{
  return finding.evidence == perf_evidencet::ASSUMED ||
         finding.evidence == perf_evidencet::UNKNOWN;
}

/// \return true if \p finding has low confidence (`--perf-recall`): such
///   findings are reported separately from all others
static bool is_low_confidence(const perf_findingt &finding)
{
  return finding.low_confidence.has_value();
}

/// \return true if \p finding was gated as small: such findings are not
///   reported by default
static bool is_small(const perf_findingt &finding)
{
  return finding.size.has_value() &&
         finding.size->category == perf_size_categoryt::SMALL;
}

/// \return the size category of \p finding (large if it was not gated)
static perf_size_categoryt size_category(const perf_findingt &finding)
{
  return finding.size.has_value() ? finding.size->category
                                  : perf_size_categoryt::LARGE;
}

static json_objectt json_size(const perf_size_gatet &size)
{
  json_objectt result;
  result["category"] = json_stringt{as_string(size.category)};
  if(!size.reason.empty())
    result["reason"] = json_stringt{size.reason};
  result["saving"] = json_stringt{size.saving};
  result["tripCount"] = json_stringt{size.trip_count};
  result["work"] = json_stringt{size.work};
  json_arrayt evidence;
  for(const auto &e : size.evidence)
    evidence.push_back(json_stringt{e});
  result["evidence"] = std::move(evidence);
  return result;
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
  if(!record.pattern.empty())
    result["pattern"] = json_stringt{record.pattern};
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
    if(record.size.has_value())
      result["sizeGate"] = json_size(*record.size);
    if(record.low_confidence.has_value())
    {
      result["confidence"] = json_stringt{"low"};
      result["confidenceReason"] = json_stringt{*record.low_confidence};
    }
  }
  if(record.cap.has_value())
  {
    json_objectt cap;
    if(record.cap->value.has_value())
      cap["value"] = json_numbert{integer2string(*record.cap->value)};
    cap["text"] = json_stringt{record.cap->text};
    result["cap"] = std::move(cap);
  }
  if(!record.notes.empty())
  {
    json_arrayt notes;
    for(const auto &note : record.notes)
      notes.push_back(json_stringt{note});
    result["notes"] = std::move(notes);
  }
  if(!record.external_summaries.empty())
  {
    json_arrayt external;
    for(const auto &entry : record.external_summaries)
    {
      json_objectt e;
      e["callee"] = json_stringt{entry.first};
      e["library"] = json_stringt{entry.second};
      external.push_back(std::move(e));
    }
    result["externalSummaries"] = std::move(external);
  }
  if(record.details.is_object())
  {
    std::ostringstream score;
    score << std::fixed << std::setprecision(2) << record.score;
    result["score"] = json_numbert{score.str()};
    result["details"] = record.details;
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
  if(finding_class == "F6")
    return "Linear search: each iteration searches a collection that the "
           "loop does not grow";
  if(finding_class == "F7")
    return "Accumulation quadratic: each iteration walks a collection that "
           "the iterations grow";
  if(finding_class == "F8")
    return "Invalidated text cache: an append that is cheap only while a "
           "cache is valid copies the whole text after this code";
  if(finding_class == "P1")
    return "Per-request address-space operation: a mapping, a large "
           "allocation or a descriptor per request in a multi-threaded "
           "program serialises the threads on a kernel lock";
  if(finding_class == "X1")
    return "Expensive library operation per item: an NSS lookup, a name "
           "resolution, a regular-expression compilation, a locale load, "
           "dlopen, popen or system per iteration or request, with a key "
           "that does not change, so that its result could be cached";
  if(finding_class == "X1p")
    return "A process per item: popen or system per iteration or request "
           "with a command that is not a query of fixed facts, so that its "
           "result is not cacheable; running the command once for all items "
           "removes the cost";
  if(finding_class == "X1b")
    return "System calls on constant paths per call: a library function "
           "that its clients call in loops stats, opens or reads a constant "
           "path, or reads /proc or /sys, on every call";
  if(finding_class == "C1")
    return "Expensive work under a lock: a critical section contains "
           "input/output, sleeping calls, allocation or input-dependent "
           "loops";
  if(finding_class == "S1")
    return "Small input/output per element: a system call that moves a few "
           "bytes, syncs or flushes once per iteration of a loop over data";
  if(finding_class == "L-pad")
    return "Struct padding per instance: sorting the members by alignment "
           "removes padding holes and tail padding of a struct with many "
           "instances";
  if(finding_class == "L-chunk")
    return "Allocator size class crossed: a reorder or a narrowing of "
           "members brings the struct into the allocator's next smaller "
           "size class";
  if(finding_class == "L-cap")
    return "Worst-case inline buffers per instance: character buffers of at "
           "least 256 bytes inline, or reserved to a maximum, in a struct "
           "with many instances";
  if(finding_class == "P-max")
    return "Preallocation for a maximum: memory allocated for every "
           "possible descriptor or connection (the descriptor limit or a "
           "configured maximum), used or not";
  if(finding_class == "RT")
    return "Growth and retention: memory that grows with the number of "
           "requests rather than with the live working set";
  if(finding_class == "RT-ins")
    return "Growth and retention: an insertion per request into a "
           "long-lived container that no removal, cap or eviction bounds";
  if(finding_class == "RT-cache")
    return "Growth and retention: a cache keyed by request data without a "
           "bound or eviction";
  if(finding_class == "RT-pool")
    return "Growth and retention: an allocation per request from a pool "
           "that lives longer than the request, or a per-connection "
           "allocator that keeps the peak of a finished request";
  if(finding_class == "RT-cap")
    return "Growth and retention: a buffer of a long-lived object that "
           "grows to the largest message and never shrinks";
  if(finding_class == "M1q")
    return "Quadratic retained copies: each iteration keeps a copy whose "
           "size grows with the iterations, so that peak memory is "
           "quadratic where linear suffices";
  if(finding_class == "M1r")
    return "Whole input held for one forward pass: the whole input is read "
           "into one buffer and processed by one pass that only moves "
           "forward, so that peak memory grows with the input where a "
           "bounded buffer would do";
  if(finding_class == "J-M")
    return "Memory overhead per item in a JVM collection: boxed numbers, "
           "small collections nested per key, collections as keys of fixed "
           "arity, LinkedLists only appended to and iterated, "
           "default-capacity collections per small object, numbers kept as "
           "text";
  return "Quadratic accumulation: each append costs time linear in the size "
         "accumulated so far";
}

static jsont sarif_report(const std::vector<perf_findingt> &findings)
{
  json_arrayt rules;
  const char *const ids[]{"F1",    "F2",     "F4",       "F6",      "F7",
                          "F8",    "P1",     "X1",       "X1p",     "X1b",
                          "C1",    "S1",     "L-pad",    "L-chunk", "L-cap",
                          "P-max", "RT-ins", "RT-cache", "RT-pool", "RT-cap",
                          "M1q",   "M1r",    "J-M"};
  for(const char *id : ids)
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
    if(is_small(finding))
      continue;
    json_objectt result;
    // the L findings, and RT findings with a sub-rule, by their sub-rule
    result["ruleId"] = json_stringt{
      finding.finding_class == "L" ||
          (finding.finding_class == "RT" && !finding.pattern.empty())
        ? finding.pattern
        : finding.finding_class};
    result["level"] = json_stringt{
      is_assumed(finding) || is_low_confidence(finding) ||
          size_category(finding) != perf_size_categoryt::LARGE
        ? "note"
        : "warning"};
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
    loop_message["text"] =
      json_stringt{finding.finding_class == "L" ? "type declaration" : "loop"};
    loop["message"] = std::move(loop_message);
    json_arrayt related;
    related.push_back(std::move(loop));
    result["relatedLocations"] = std::move(related);

    json_objectt properties;
    if(!finding.pattern.empty())
    {
      properties["class"] = json_stringt{finding.finding_class};
      properties["pattern"] = json_stringt{finding.pattern};
    }
    properties["evidence"] = json_stringt{as_string(finding.evidence)};
    properties["compilerMayHoist"] =
      jsont::json_boolean(finding.compiler_may_hoist);
    if(finding.size.has_value())
      properties["sizeGate"] = json_size(*finding.size);
    if(finding.low_confidence.has_value())
    {
      properties["confidence"] = json_stringt{"low"};
      properties["confidenceReason"] = json_stringt{*finding.low_confidence};
    }
    if(!finding.notes.empty())
    {
      json_arrayt notes;
      for(const auto &note : finding.notes)
        notes.push_back(json_stringt{note});
      properties["notes"] = std::move(notes);
    }
    if(finding.finding_class == "L" && finding.details.is_object())
    {
      std::ostringstream score;
      score << std::fixed << std::setprecision(2) << finding.score;
      properties["score"] = json_numbert{score.str()};
      properties["details"] = finding.details;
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

/// \return the JSON report: findings, assumed findings, small findings,
///   findings of low confidence (`--perf-recall`), dropped candidates and
///   statistics
static json_objectt json_report(
  const std::vector<perf_findingt> &findings,
  const std::vector<perf_findingt> &dropped,
  perf_statisticst &run)
{
  std::map<std::string, std::size_t> finding_counts;
  std::map<std::string, std::size_t> dropped_counts;
  std::map<std::string, std::size_t> size_counts;
  for(const auto &finding : findings)
  {
    ++finding_counts
      [finding.finding_class + "/" +
       (is_low_confidence(finding) ? std::string{"low"}
                                   : as_string(finding.evidence))];
    if(finding.size.has_value() && !is_low_confidence(finding))
      ++size_counts[as_string(finding.size->category)];
  }
  for(const auto &record : dropped)
    ++dropped_counts[record.finding_class];

  json_objectt report;
  json_arrayt findings_json;
  json_arrayt assumed_json;
  json_arrayt small_json;
  json_arrayt low_json;
  for(const auto &finding : findings)
  {
    (is_low_confidence(finding) ? low_json
     : is_small(finding)        ? small_json
     : is_assumed(finding)      ? assumed_json
                                : findings_json)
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
  json_objectt by_size;
  for(const auto &c : size_counts)
    by_size[c.first] = json_numbert{std::to_string(c.second)};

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
  statistics["boundFunctions"] =
    json_numbert{std::to_string(run.bound_functions)};
  statistics["boundSeconds"] = json_numbert{std::to_string(run.bound_seconds)};
  statistics["findings"] = std::move(counts);
  statistics["sizeCategories"] = std::move(by_size);
  statistics["dropped"] = std::move(dropped_by_class);
  statistics["slowestFunctions"] = std::move(slowest);
  json_objectt loading;
  loading["files"] = json_numbert{std::to_string(run.summary_files)};
  loading["bytes"] = json_numbert{std::to_string(run.summary_bytes)};
  loading["summaries"] = json_numbert{std::to_string(run.summaries_loaded)};
  loading["seconds"] = json_numbert{std::to_string(run.load_seconds)};
  statistics["summaryFiles"] = std::move(loading);
  statistics["summariesSeconds"] =
    json_numbert{std::to_string(run.summaries_seconds)};
  statistics["detectorsSeconds"] =
    json_numbert{std::to_string(run.detectors_seconds)};
  json_objectt rss;
  rss["model"] = json_numbert{std::to_string(run.peak_rss_kb_model)};
  rss["loaded"] = json_numbert{std::to_string(run.peak_rss_kb_loaded)};
  rss["summarised"] = json_numbert{std::to_string(run.peak_rss_kb_summarised)};
  rss["end"] = json_numbert{std::to_string(run.peak_rss_kb_end)};
  statistics["peakRssKB"] = std::move(rss);
  json_objectt calls;
  for(const auto &c : run.external_calls)
    calls[c.first] = json_numbert{std::to_string(c.second)};
  statistics["externalCalls"] = std::move(calls);

  if(run.critical_sections.is_object())
  {
    const json_objectt &census = to_json_object(run.critical_sections);
    statistics["criticalSections"] = census["statistics"];
    report["criticalSections"] = census["regions"];
  }

  report["findings"] = std::move(findings_json);
  report["assumed"] = std::move(assumed_json);
  report["small"] = std::move(small_json);
  // Only with --perf-recall, so that the default report is unchanged.
  if(!low_json.empty())
    report["lowConfidence"] = std::move(low_json);
  report["dropped"] = std::move(dropped_json);
  report["statistics"] = std::move(statistics);
  return report;
}

/// Write \p finding to \p out.
static void text_finding(const perf_findingt &finding, std::ostream &out)
{
  out << text_location(finding.site_location) << ": " << finding.finding_class
      << " [" << as_string(finding.evidence) << "] in " << finding.function;
  if(!finding.operation.empty())
    out << ": " << finding.operation;
  if(finding.finding_class == "C1")
  {
    out << "\n  lock acquired at " << text_location(finding.loop_location)
        << "\n  score: " << std::fixed << std::setprecision(2) << finding.score
        << std::defaultfloat;
  }
  else if(finding.finding_class == "L")
  {
    // L findings have no loop: the type's declaration, and the rank
    out << "\n  type declared at " << text_location(finding.loop_location)
        << "\n  score: " << std::fixed << std::setprecision(0) << finding.score
        << std::defaultfloat;
  }
  else if(finding.finding_class == "RT")
  {
    out << "\n  function at " << text_location(finding.loop_location)
        << "\n  score: " << std::fixed << std::setprecision(2) << finding.score
        << std::defaultfloat;
  }
  else
  {
    // F8 findings have no loop: the cost arises in the callers.
    out << (finding.finding_class == "F8" || finding.pattern == "J1" ||
                !finding.in_loop
              ? "\n  function at "
              : "\n  loop at ")
        << text_location(finding.loop_location);
    if(finding.finding_class == "J-M")
    {
      out << "\n  score: " << std::fixed << std::setprecision(2)
          << finding.score << std::defaultfloat;
    }
  }
  out << "\n  cost: " << finding.size_expression << "\n  fix: " << finding.fix
      << '\n';
  if(!finding.pattern.empty())
    out << "  pattern: " << finding.pattern << '\n';
  if(finding.low_confidence.has_value())
    out << "  confidence: low: " << *finding.low_confidence << '\n';
  for(const auto &note : finding.notes)
    out << "  note: " << note << '\n';
  if(finding.compiler_may_hoist)
    out << "  note: an optimising compiler may already do this\n";
  if(finding.size.has_value())
  {
    const perf_size_gatet &size = *finding.size;
    out << "  size: " << as_string(size.category) << ", saving " << size.saving
        << "\n  trip count (n): " << size.trip_count
        << "\n  work per iteration (m): " << size.work << '\n';
    if(!size.reason.empty())
      out << "  size reason: " << size.reason << '\n';
    for(const auto &evidence : size.evidence)
      out << "  size evidence: " << evidence << '\n';
  }
}

/// Write the text report of \p findings (the small ones only if
/// \p show_small, and \p dropped if \p show_dropped) to \p out.
static void text_report(
  const std::vector<perf_findingt> &findings,
  const std::vector<perf_findingt> &dropped,
  bool show_small,
  bool show_dropped,
  std::ostream &out)
{
  // Large-saving candidates (or all findings, without gating), then those
  // of unknown size, then (if requested) the small ones; in each group the
  // findings that hold before the ones that depend on assumptions.
  static const char *const headers[] = {
    "large-saving candidates:",
    "findings of unknown size:",
    "small findings (not reported by default):"};
  const perf_size_categoryt categories[] = {
    perf_size_categoryt::LARGE,
    perf_size_categoryt::UNKNOWN,
    perf_size_categoryt::SMALL};
  bool gated = false;
  for(const auto &finding : findings)
    gated |= finding.size.has_value();
  for(std::size_t c = 0; c < 3; ++c)
  {
    if(categories[c] == perf_size_categoryt::SMALL && !show_small)
      continue;
    std::vector<const perf_findingt *> ordered;
    for(const bool assumed : {false, true})
    {
      for(const auto &finding : findings)
      {
        if(
          size_category(finding) == categories[c] &&
          is_assumed(finding) == assumed && !is_low_confidence(finding))
        {
          ordered.push_back(&finding);
        }
      }
    }
    if(ordered.empty())
      continue;
    if(gated)
      out << headers[c] << '\n';
    bool assumed_header = false;
    for(const auto *finding : ordered)
    {
      if(is_assumed(*finding) && !assumed_header)
      {
        out << "assumed findings (valid only if the calls named in the notes "
               "do not interfere):\n";
        assumed_header = true;
      }
      text_finding(*finding, out);
    }
  }
  // Findings of low confidence (--perf-recall) last, in the same order of
  // size categories.
  bool low_header = false;
  for(std::size_t c = 0; c < 3; ++c)
  {
    if(categories[c] == perf_size_categoryt::SMALL && !show_small)
      continue;
    for(const auto &finding : findings)
    {
      if(!is_low_confidence(finding) || size_category(finding) != categories[c])
      {
        continue;
      }
      if(!low_header)
      {
        out << "low-confidence findings (--perf-recall; candidates that the "
               "default mode drops):\n";
        low_header = true;
      }
      text_finding(finding, out);
    }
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
      options.get_bool_option("perf-show-small"),
      options.get_bool_option("perf-show-dropped"),
      std::cout);
  }
  return CPROVER_EXIT_SUCCESS;
}
