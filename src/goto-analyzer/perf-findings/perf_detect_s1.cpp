/*******************************************************************\

Module: Performance findings: S1 small input/output system calls

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: the detector for class S1, a system call that
/// moves a few bytes, syncs or flushes once per iteration of a loop over
/// data (see perf_small_io.h).

#include <util/arith_tools.h>
#include <util/json.h>

#include "perf_detector.h"
#include "perf_small_io.h"

#include <algorithm>
#include <sstream>

/// \return the call chain of \p op as text: `f -> g (x.c:3) -> write (x.c:9)`
static std::string s1_path_text(const perf_s1_opt &op)
{
  std::string result;
  if(op.chain.empty())
    return result;
  result = id2string(op.chain.front().function);
  for(const auto &step : op.chain)
  {
    result += " -> " + id2string(step.callee) + " (" + step.location +
              (step.through_pointer ? ", through a function pointer" : "") +
              ")";
  }
  return result;
}

/// \return the rewrite proposed for an operation of kind \p kind
static std::string s1_fix(perf_s1_kindt kind)
{
  switch(kind)
  {
  case perf_s1_kindt::READ:
    return "read into a buffer of several KiB (stdio, or a local buffer "
           "with its own cursor) instead of one system call per element";
  case perf_s1_kindt::WRITE:
    return "collect the output in a buffer (stdio, a local buffer, or "
           "writev) and write it once per buffer";
  case perf_s1_kindt::SYNC:
    return "sync once per batch of records or at the end, unless every "
           "record must be durable on its own";
  case perf_s1_kindt::FLUSH:
    return "flush once after the loop, or only when the output must be "
           "seen";
  case perf_s1_kindt::STDIO_WRITE:
    return "give the stream a buffer (setvbuf with _IOFBF) or collect the "
           "output in a buffer";
  }
  UNREACHABLE;
}

std::optional<goto_programt::const_targett>
perf_detectort::s1_reporting_loop(goto_programt::const_targett call) const
{
  std::vector<std::pair<std::size_t, goto_programt::const_targett>> containing;
  for(const auto &entry : natural_loops.loop_map)
  {
    if(entry.second.contains(call) && iterates(entry.first, entry.second))
      containing.emplace_back(entry.second.size(), entry.first);
  }
  if(containing.empty())
    return {};
  std::stable_sort(
    containing.begin(),
    containing.end(),
    [](
      const std::pair<std::size_t, goto_programt::const_targett> &a,
      const std::pair<std::size_t, goto_programt::const_targett> &b)
    { return a.first < b.first; });
  for(const auto &entry : containing)
  {
    if(small_io->retry_loop(context.function_id, entry.second, call))
      continue;
    const loop_contextt candidate =
      make_loop_context(entry.second, natural_loops.loop_map.at(entry.second));
    const auto trips = constant_trip_count(candidate);
    if(trips.has_value() && *trips <= perf_small_trip_count)
      continue;
    return entry.second;
  }
  return containing.back().second;
}

void perf_detectort::detect_s1(const loop_contextt &loop)
{
  for(const auto &call : loop.calls)
  {
    const std::vector<perf_s1_opt> ops =
      small_io->call_ops(context.function_id, call);
    if(ops.empty())
      continue;
    const auto reporting = s1_reporting_loop(call);
    if(!reporting.has_value() || *reporting != loop.header)
      continue;
    for(const auto &op : ops)
      s1_report(loop, call, op);
  }
}

void perf_detectort::s1_report(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_s1_opt &op)
{
  perf_findingt record = make_record("S1", loop, call);
  const std::string path = s1_path_text(op);
  record.notes.push_back("kind: " + as_string(op.kind));
  record.notes.push_back("path: " + path);
  if(!continues_iterating(loop, call))
  {
    record.reason =
      "the call is on a path that leaves the loop (an error or end path)";
    dropped.push_back(std::move(record));
    return;
  }
  if(
    const auto retry =
      small_io->retry_loop(context.function_id, loop.header, call))
  {
    record.reason = "a retry loop: " + *retry;
    dropped.push_back(std::move(record));
    return;
  }
  if(
    const auto chunk = small_io->chunk_transfer(
      context.function_id, loop.header, *loop.loop, call))
  {
    record.reason = *chunk;
    dropped.push_back(std::move(record));
    return;
  }
  perf_s1_judgementt judgement =
    small_io->judge(context.function_id, *loop.loop, op);
  if(judgement.drop.has_value())
  {
    record.reason = *judgement.drop;
    dropped.push_back(std::move(record));
    return;
  }
  // (a call guarded by `i % K == 0` or by a counter reset every K items,
  // in this loop or in a function on the path, runs once per K items)
  const std::optional<perf_s1_batcht> batch = combine_batches(
    op.batch,
    small_io->batch_guard(context.function_id, loop.header, *loop.loop, call));
  if(batch.has_value())
  {
    const std::string text = "the call runs once per " +
                             integer2string(batch->per) +
                             " iterations or calls (" + batch->text + ")";
    if(batch->per >= perf_small_trip_count)
    {
      record.reason = "batched: " + text;
      dropped.push_back(std::move(record));
      return;
    }
    judgement.notes.push_back("batched: " + text);
    judgement.factors.emplace_back(
      "batched", 1.0 / static_cast<double>(batch->per.to_long()));
  }
  const perf_s1_descriptort &descriptor = op.descriptor;
  if(op.variable)
  {
    record.reason =
      "variable size: the size is not a constant and the "
      "buffer moved is not an object of known size";
    dropped.push_back(std::move(record));
    return;
  }
  std::string bytes_text;
  if(op.bytes.has_value())
  {
    bytes_text =
      (op.bounded_by.has_value() ? "at most " : "") +
      integer2string(*op.bytes) + (*op.bytes == 1 ? " byte" : " bytes") +
      (op.size_of ? " (a sizeof)" : "") +
      (op.bounded_by.has_value() ? " (" + *op.bounded_by + ")" : std::string{});
    record.notes.push_back("bytes: " + bytes_text);
  }
  if(op.bounded_by.has_value())
  {
    judgement.notes.push_back(
      "variable size: the size is not a constant, the buffer bounds it");
    judgement.factors.emplace_back("variable size", 0.5);
  }
  record.notes.push_back(
    "descriptor: `" + descriptor.text + "`: " + as_string(descriptor.channel) +
    (descriptor.evidence.empty() ? "" : " (" + descriptor.evidence + ")") +
    (descriptor.unbuffered ? ", without a buffer" : ""));
  record.notes.insert(
    record.notes.end(), judgement.notes.begin(), judgement.notes.end());
  bool through_pointer = false;
  for(const auto &step : op.chain)
    through_pointer |= step.through_pointer;
  if(through_pointer)
  {
    record.evidence = perf_evidencet::ASSUMED;
    record.notes.push_back(
      "assumed: the path goes through a function pointer, whose target may "
      "be another function");
  }
  record.size_expression =
    "per iteration: one " + id2string(op.primitive) +
    (bytes_text.empty() ? std::string{} : " of " + bytes_text) +
    (op.chain.size() > 1
       ? " (through " + id2string(op.chain.front().callee) + ")"
       : std::string{});
  record.fix = s1_fix(op.kind);
  record.work.kind = perf_workt::kindt::SYSTEM_CALLS;
  if(judgement.not_large.has_value())
    record.not_large = judgement.not_large;
  json_objectt details;
  details["kind"] = json_stringt{as_string(op.kind)};
  details["primitive"] = json_stringt{op.primitive};
  if(op.bytes.has_value())
    details["bytes"] = json_numbert{integer2string(*op.bytes)};
  if(op.bounded_by.has_value())
    details["bounded_by"] = json_stringt{*op.bounded_by};
  details["channel"] = json_stringt{as_string(descriptor.channel)};
  details["descriptor"] = json_stringt{descriptor.text};
  details["site"] = json_stringt{op.chain.back().location};
  details["path"] = json_stringt{path};
  json_arrayt factors;
  for(const auto &factor : judgement.factors)
  {
    std::ostringstream value;
    value << factor.second;
    json_objectt f;
    f["name"] = json_stringt{factor.first};
    f["factor"] = json_numbert{value.str()};
    factors.push_back(std::move(f));
  }
  details["factors"] = std::move(factors);
  record.details = std::move(details);
  findings.push_back(std::move(record));
}
