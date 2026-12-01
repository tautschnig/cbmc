/*******************************************************************\

Module: Performance findings: F7 accumulation quadratics

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F7, accumulation quadratics: each iteration of a
/// loop walks a collection, at a cost linear in its current size, and grows
/// the same collection by a constant number of items. The walk and the
/// growth may be in different callees, several calls down, in the
/// candidates of a call through a function pointer, or in an inner loop of
/// the same function (see doc/perf-analysis/design/accumulation-detector.md).

#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "perf_body_facts.h"
#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

/// \return the path \p path of a callee in terms of the call's argument
///   \p argument, as text
static std::string
argument_path_text(const perf_patht &path, std::string argument)
{
  if(path.steps.empty())
    return argument;
  if(argument.find_first_of(" +-*&()[]") != std::string::npos)
    argument = "(" + argument + ")";
  perf_patht p = path;
  if(
    !p.steps.empty() && p.steps.back().dereference &&
    p.steps.back().field.tag.empty())
  {
    p.steps.pop_back();
  }
  return p.to_string(argument);
}

/// \return true if \p path names a list (the first element, reached by a
///   dereference of the head holder) rather than an integer location
static bool is_list(const perf_patht &path)
{
  return !path.steps.empty() && path.steps.back().dereference &&
         path.steps.back().field.tag.empty();
}

std::vector<perf_detectort::f7_sitet>
perf_detectort::f7_sites(const loop_contextt &loop, bool growth) const
{
  std::vector<f7_sitet> result;
  const std::set<unsigned> once = perf_once_region(context, true, loop.loop);
  for(const auto &t : loop.calls)
  {
    if(
      growth &&
      (!continues_iterating(loop, t) || once.count(t->location_number) != 0))
      continue;
    const irep_idt name = perf_callee_name(t->call_function());
    const std::vector<irep_idt> targets = context.call_targets(t);
    const bool through_pointer = targets.size() != 1 ||
                                 targets.front() != name ||
                                 t->call_function().id() != ID_symbol;
    const auto &arguments = t->call_arguments();
    for(const auto &target : targets)
    {
      if(perf_library_effects(target).has_value())
        continue;
      const function_summaryt *summary = context.body_summary(target);
      if(summary == nullptr)
        continue;
      auto add = [&](const perf_patht &path, const std::string &increment)
      {
        if(path.parameter >= arguments.size())
          return;
        f7_sitet site;
        site.call = t;
        site.callee = target;
        site.through_pointer = through_pointer;
        site.base = skip_typecast(arguments[path.parameter]);
        site.path = path;
        site.increment = increment;
        const auto bucket = summary->buckets.find(path);
        if(bucket != summary->buckets.end())
          site.bucket = bucket->second;
        result.push_back(site);
      };
      // Through a function pointer only the steps of one candidate (walk
      // and growth in the same call) are used.
      for(const auto &step : summary->steps)
        add(step.first, step.second);
      if(through_pointer)
        continue;
      if(growth)
      {
        for(const auto &grown : summary->grown_fields)
          add(grown.first, grown.second);
        for(const auto &list : summary->grown_lists)
          add(list, "1");
      }
      else
      {
        for(const auto &path : summary->cost.paths)
          add(path, {});
      }
    }
  }
  return result;
}

bool perf_detectort::in_inner_loop(
  const loop_contextt &loop,
  goto_programt::const_targett a,
  goto_programt::const_targett b) const
{
  for(const auto &inner : natural_loops.loop_map)
  {
    if(
      inner.first != loop.header && loop.contains(inner.first) &&
      inner.second.contains(a) && inner.second.contains(b))
    {
      return true;
    }
  }
  return false;
}

void perf_detectort::detect_f7(const loop_contextt &loop)
{
  detect_f7_nested(loop);
  const std::vector<f7_sitet> walks = f7_sites(loop, false);
  if(walks.empty())
    return;
  const std::vector<f7_sitet> growths = f7_sites(loop, true);
  for(const auto &walk : walks)
  {
    std::set<irep_idt> growing;
    std::optional<f7_sitet> growth;
    for(const auto &g : growths)
    {
      if(g.base != walk.base || g.path.steps != walk.path.steps)
        continue;
      // A growth through a function pointer counts only together with the
      // walk of the same candidate.
      if(
        (g.through_pointer || walk.through_pointer) &&
        (g.call != walk.call || g.callee != walk.callee))
      {
        continue;
      }
      growing.insert(g.callee);
      if(
        !growth.has_value() ||
        (g.call == walk.call && growth->call != walk.call))
        growth = g;
    }
    // Reported at the innermost loop that repeats both.
    if(!growth.has_value() || in_inner_loop(loop, walk.call, growth->call))
      continue;
    f7_report(loop, walk, *growth, growing);
  }
}

void perf_detectort::f7_report(
  const loop_contextt &loop,
  const f7_sitet &walk,
  const f7_sitet &growth,
  const std::set<irep_idt> &growing)
{
  if(
    f4_reported.count(
      {loop.header->location_number, walk.call->location_number}) != 0)
  {
    return;
  }
  const std::string text =
    argument_path_text(walk.path, context.to_string(walk.base));
  if(!edited.insert({loop.header->location_number, text}).second)
    return;
  perf_findingt record = make_record("F7", loop, walk.call);
  if(walk.callee != record.callee)
    record.callee = walk.callee;
  const bool list = is_list(walk.path);

  if(walk.bucket.has_value() && !walk.bucket->fixed)
  {
    record.reason =
      "`" + text + "` is one bucket of the table at `" +
      argument_path_text(walk.bucket->array, context.to_string(walk.base)) +
      "`, whose bucket array may be reallocated as it grows (amortised "
      "constant per call)";
    dropped.push_back(record);
    return;
  }
  if(!list)
  {
    if(const auto limited = growth_limited(walk.path, growing))
    {
      record.reason = "no evidence that `" + text + "` grows: " + *limited;
      dropped.push_back(record);
      return;
    }
  }

  // The object must be the same in every iteration, and the members on the
  // way must not be reset other than by the calls that grow it.
  std::set<perf_fieldt> fields = walk.path.loaded_fields();
  if(const auto field = walk.path.last_field())
    fields.insert(*field);
  std::set<irep_idt> skip = growing;
  skip.insert(walk.callee);
  auto check = [&](interferencet &why)
  {
    if(value_invariant(loop, walk.call, walk.base, walk.call, why))
      field_interference(loop, fields, &walk.base, walk.call, skip, why);
    return !why.found;
  };
  interferencet strict;
  if(!check(strict))
  {
    interferencet assumed;
    assumed.ignore_unknown_calls = true;
    if(!check(assumed))
    {
      record.reason =
        "the collection may differ between iterations: " + strict.reason;
      dropped.push_back(record);
      return;
    }
    record.evidence = perf_evidencet::ASSUMED;
    for(const auto &name : assumed.assumed_callees)
    {
      record.notes.push_back(
        "assumes that `" + name + "` does not reset `" + text + "`");
    }
  }
  for(const auto &name : skip)
  {
    const function_summaryt *summary = context.body_summary(name);
    if(summary != nullptr && summary->effects.unknown)
    {
      record.evidence = perf_evidencet::ASSUMED;
      record.notes.push_back(
        "assumes that `" + id2string(name) + "` does not reset `" + text +
        "` (it calls functions with unknown effects)");
    }
  }
  if(walk.through_pointer)
  {
    record.evidence = perf_evidencet::ASSUMED;
    record.notes.push_back(
      "assumes that the call through a function pointer calls `" +
      id2string(walk.callee) + "` (one of its candidates)");
  }

  const std::string grows_by =
    growth.increment.empty() ? std::string{"1"} : growth.increment;
  const std::string what = list ? "the list `" + text + "`" : "`" + text + "`";
  const std::string walks = "`" + id2string(walk.callee) +
                            "` takes time linear in " +
                            (list ? "the length of " : "the value of ") + what;
  if(growth.call == walk.call && growth.callee == walk.callee)
  {
    record.notes.push_back(
      walks + " and grows it by " + grows_by + " per call (from its summary)");
  }
  else
  {
    record.notes.push_back(walks + " (from its summary)");
    record.notes.push_back(
      "`" + id2string(growth.callee) + "` grows it by " + grows_by +
      " per call (from its summary)" + perf_line_of(*growth.call));
  }
  if(walk.bucket.has_value())
  {
    record.notes.push_back(
      "the collection is one bucket of the fixed-size array `" +
      argument_path_text(walk.bucket->array, context.to_string(walk.base)) +
      "`: O(n^2 / buckets)");
  }
  record.size_expression =
    "each iteration costs O(" + std::string{list ? "length of " : ""} + "`" +
    text + "`) and grows it by " + grows_by + ": O(n^2) for n iterations";
  record.fix = list ? "keep a pointer to the tail, or an index (e.g. a hash "
                      "table) of the list, instead of walking it per call"
                    : "keep an index (e.g. a hash table) of the collection, "
                      "or add without searching or moving and sort or "
                      "deduplicate once after the loop";
  findings.push_back(record);
}

void perf_detectort::detect_f7_nested(const loop_contextt &loop)
{
  // Exit conditions of the outer loop: a variable they mention counts the
  // loop's own iterations, not collected items.
  std::vector<exprt> exits;
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    for(const auto &target : t->targets)
    {
      if(!loop.contains(target))
        exits.push_back(t->condition());
    }
  }
  const std::set<unsigned> once = perf_once_region(context, true, loop.loop);
  for(const auto &inner : natural_loops.loop_map)
  {
    if(inner.first == loop.header || !loop.contains(inner.first))
      continue;
    const auto bound = perf_counted_bound(context, inner.second);
    if(!bound.has_value() || bound->bounds.size() != 1)
      continue;
    const exprt &b = skip_typecast(bound->bounds.front());
    if(b.id() != ID_symbol)
      continue;
    const irep_idt &v = to_symbol_expr(b).identifier();
    if(context.is_global(v) || context.is_dirty(v))
      continue;
    bool in_exit = false;
    for(const auto &exit : exits)
      in_exit |= has_symbol_expr(exit, v, false);
    if(in_exit)
      continue;
    // All assignments to v in the outer loop are increments by constants
    // outside the inner loop, at least one of them repeats, and none is in
    // the inner loop.
    const auto definitions = context.definitions.find(v);
    if(definitions == context.definitions.end())
      continue;
    std::optional<goto_programt::const_targett> increment;
    bool valid = true;
    for(const auto &d : definitions->second)
    {
      if(!loop.contains(d))
        continue;
      if(inner.second.contains(d) || !d->is_assign())
      {
        valid = false;
        break;
      }
      const exprt &rhs = skip_typecast(d->assign_rhs());
      if(
        rhs.id() != ID_plus || rhs.operands().size() != 2 ||
        skip_typecast(to_plus_expr(rhs).op0()) != b ||
        !skip_typecast(to_plus_expr(rhs).op1()).is_constant())
      {
        valid = false;
        break;
      }
      if(continues_iterating(loop, d) && once.count(d->location_number) == 0)
      {
        increment = d;
      }
    }
    if(!valid || !increment.has_value())
      continue;
    const std::string name = id2string(context.ns.lookup(v).base_name);
    if(!edited.insert({loop.header->location_number, name}).second)
      continue;
    perf_findingt record = make_record("F7", loop, inner.first);
    record.operation = "inner loop over `" + name + "` items";
    record.notes.push_back(
      "the inner loop" + perf_line_of(*inner.first) + " runs `" + name +
      "` times, and the loop increases `" + name + "` by " +
      context.to_string(
        to_plus_expr(skip_typecast((*increment)->assign_rhs())).op1()) +
      perf_line_of(**increment));
    record.size_expression = "each iteration costs O(`" + name +
                             "`) and grows it: O(n^2) for n iterations";
    record.fix =
      "keep an index (e.g. a hash set) of the items collected so far instead "
      "of searching them in every iteration";
    findings.push_back(record);
  }
}
