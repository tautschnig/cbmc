/*******************************************************************\

Module: Performance findings: F2, searches from a cursor repeated

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F2, a tail rescan: a loop that searches a
/// collection from a cursor to its end in every iteration (perf_tail.h),
/// moves the cursor, but not by the search's result, and does not change
/// the collection. Each iteration searches the rest again: O(n*m) for n
/// iterations and m items after the cursor, when the match is far (ron's
/// `escaped_byte_buf`: `find('"')` per escape of one string).

#include <util/symbol.h>

#include "perf_detector.h"
#include "perf_tail.h"
#include "perf_util.h"

#include <algorithm>

/// \return true if \p a is \p b or a prefix of it (the same root, and the
///   steps of \p a begin those of \p b)
static bool path_prefix(const perf_patht &a, const perf_patht &b)
{
  if(a.root != b.root || a.steps.size() > b.steps.size())
    return false;
  if(
    a.root == perf_patht::roott::PARAMETER ? a.parameter != b.parameter
                                           : a.variable != b.variable)
  {
    return false;
  }
  return std::equal(a.steps.begin(), a.steps.end(), b.steps.begin());
}

/// \return \p path as text, with the name of its root
static std::string
path_text(const function_contextt &context, const perf_patht &path)
{
  std::string root;
  const irep_idt *identifier = nullptr;
  const auto &parameters = context.goto_function.parameter_identifiers;
  if(path.root == perf_patht::roott::PARAMETER)
  {
    if(path.parameter < parameters.size())
      identifier = &parameters[path.parameter];
  }
  else
    identifier = &path.variable;
  const symbolt *symbol = nullptr;
  if(identifier != nullptr && !context.ns.lookup(*identifier, symbol))
    root = id2string(symbol->base_name);
  if(path.root == perf_patht::roott::VARIABLE && path.steps.empty())
    return root.empty() ? path.to_string() : root;
  return path.to_string(root);
}

/// \return why \p loop may change the collection at \p collection (an
///   assignment into it, or a call whose summary grows, shrinks, resets or
///   writes a member on its path); empty if it does not. Calls with unknown
///   effects are recorded in \p assumed.
static std::string collection_written(
  const function_contextt &context,
  const loop_contextt &loop,
  goto_programt::const_targett walk,
  const perf_patht &collection,
  std::set<std::string> &assumed)
{
  const auto last = collection.last_field();
  for(const auto &t : *loop.loop)
  {
    if(t->is_assign())
    {
      const auto path = context.lvalue_path(t->assign_lhs(), true);
      if(
        path.has_value() &&
        (path_prefix(collection, *path) || path_prefix(*path, collection)))
      {
        return "`" + context.to_string(t->assign_lhs()) + "`" +
               perf_line_of(*t);
      }
      continue;
    }
    if(!t->is_function_call() || t == walk)
      continue;
    const irep_idt callee = perf_callee_name(t->call_function());
    const function_summaryt *summary = context.body_summary(callee);
    if(summary == nullptr || summary->effects.unknown)
    {
      assumed.insert(id2string(callee));
      continue;
    }
    if(last.has_value() && summary->effects.written_fields.count(*last) != 0)
      return "`" + id2string(callee) + "` writes it" + perf_line_of(*t);
    auto changes = [&](const perf_patht &path)
    {
      if(path.root != perf_patht::roott::PARAMETER)
        return false;
      const auto &arguments = t->call_arguments();
      if(
        path.parameter >= arguments.size() ||
        arguments[path.parameter].type().id() != ID_pointer)
      {
        return false;
      }
      const auto object =
        context.value_path(arguments[path.parameter], true, t);
      if(!object.has_value())
        return false;
      const auto lifted = perf_substitute(path, *object);
      return lifted.has_value() && path_prefix(collection, *lifted);
    };
    for(const auto &grown : summary->grown_fields)
    {
      if(changes(grown.first))
        return "`" + id2string(callee) + "` grows it" + perf_line_of(*t);
    }
    for(const auto *set :
        {&summary->shrunk_fields,
         &summary->reset_fields,
         &summary->grown_lists})
    {
      for(const auto &path : *set)
      {
        if(changes(path))
          return "`" + id2string(callee) + "` changes it" + perf_line_of(*t);
      }
    }
  }
  return {};
}

void perf_detectort::detect_f2_tail(const loop_contextt &loop)
{
  const std::vector<goto_programt::const_targett> instructions{
    loop.loop->begin(), loop.loop->end()};
  std::optional<std::set<std::pair<perf_patht, perf_patht>>> consumed;
  for(const auto &call : loop.calls)
  {
    if(innermost.at(call) != loop.header)
      continue;
    const std::vector<perf_tail_walkt> walks =
      perf_call_tail_walks(context, call);
    if(walks.empty())
      continue;
    const irep_idt callee = perf_callee_name(call->call_function());
    const bool own = id2string(callee).compare(0, 17, "perf_rust::tail::") == 0;
    perf_findingt record = make_record("F2", loop, call);
    auto drop = [&](const std::string &reason)
    {
      record.reason = reason;
      dropped.push_back(record);
    };
    if(!continues_iterating(loop, call))
    {
      drop("the search is not on a path that continues the loop");
      continue;
    }
    const std::set<irep_idt> dependents = perf_result_dependents(context, call);
    for(const auto &walk : walks)
    {
      const std::string cursor = path_text(context, walk.cursor);
      const std::string collection = path_text(context, walk.collection);
      const std::vector<perf_cursor_movet> moves = perf_cursor_moves(
        context,
        instructions,
        walk.cursor,
        dependents,
        context.goto_function.body.instructions.end());
      if(moves.empty())
      {
        drop("the loop does not move the cursor `" + cursor + "`");
        continue;
      }
      const auto by_result = std::find_if(
        moves.begin(),
        moves.end(),
        [](const perf_cursor_movet &m) { return m.by_result; });
      if(by_result != moves.end())
      {
        drop(
          "the loop advances the cursor `" + cursor +
          "` by the search's result" + perf_line_of(*by_result->at) +
          " (a linear scan)");
        continue;
      }
      if(!consumed.has_value())
        consumed = perf_consumed_tail_walks(context, instructions);
      if(consumed->count({walk.collection, walk.cursor}) != 0)
      {
        drop(
          "the loop advances the cursor `" + cursor +
          "` by the result of another search from it (a linear scan that "
          "measures each token twice)");
        continue;
      }
      std::set<std::string> assumed;
      const std::string written =
        collection_written(context, loop, call, walk.collection, assumed);
      if(!written.empty())
      {
        drop("the loop may change `" + collection + "`: " + written);
        continue;
      }
      record.evidence = own && assumed.empty() ? perf_evidencet::PROVEN
                                               : perf_evidencet::ASSUMED;
      for(const auto &name : assumed)
      {
        record.notes.push_back(
          "assumes that `" + name + "` does not change `" + collection + "`");
      }
      if(!own)
      {
        record.notes.push_back(
          "`" + id2string(callee) + "` searches `" + collection + "` from `" +
          cursor + "` towards its end (from its summary): " + walk.origin);
      }
      for(const auto &move : moves)
      {
        record.notes.push_back(
          "the loop moves the cursor" + perf_line_of(*move.at) +
          (move.through_call ? " (in a call)" : ""));
      }
      record.size_expression =
        "per iteration: a search of `" + collection + "` from the cursor `" +
        cursor +
        "` towards its end (up to the first match), while the loop moves "
        "the cursor, but not by the search's result: O(n*m) for n "
        "iterations and m items after the cursor; iterations: " +
        iterations(loop, call, record.operation);
      record.fix =
        "search once and keep the position found while the cursor is before "
        "it, or search only the part that the iteration consumes";
      record.work.kind = perf_workt::kindt::SEARCH;
      findings.push_back(record);
      break;
    }
  }
}
