/*******************************************************************\

Module: Performance findings: searches from a cursor to the end

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: searches from a cursor to the end

#include "perf_tail.h"

#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include "perf_function_context.h"
#include "perf_rust.h"
#include "perf_util.h"

/// \return \p path (rooted at a parameter of the callee of \p call, or at a
///   global) in terms of the function of \p context
static std::optional<perf_patht> caller_path(
  const function_contextt &context,
  goto_programt::const_targett call,
  const perf_patht &path)
{
  if(path.root == perf_patht::roott::GLOBAL)
    return path;
  if(path.root != perf_patht::roott::PARAMETER)
    return {};
  const auto &arguments = call->call_arguments();
  if(path.parameter >= arguments.size())
    return {};
  const exprt &argument = arguments[path.parameter];
  if(argument.type().id() != ID_pointer)
    return {};
  const auto object = context.value_path(argument, true, call);
  if(!object.has_value())
    return {};
  return perf_substitute(path, *object);
}

std::vector<perf_tail_walkt> perf_call_tail_walks(
  const function_contextt &context,
  goto_programt::const_targett call)
{
  std::vector<perf_tail_walkt> result;
  const function_summaryt *summary =
    context.body_summary(perf_callee_name(call->call_function()));
  if(summary == nullptr)
    return result;
  for(const auto &walk : summary->tail_walks)
  {
    const auto collection = caller_path(context, call, walk.first.first);
    const auto cursor = caller_path(context, call, walk.first.second);
    if(!collection.has_value() || !cursor.has_value())
      continue;
    std::string origin = walk.second;
    if(origin.empty())
    {
      // the search itself: the calling function and the line
      const symbolt *symbol = nullptr;
      origin = context.ns.lookup(context.function_id, symbol) ||
                   symbol->pretty_name.empty()
                 ? id2string(context.function_id)
                 : id2string(symbol->pretty_name);
      origin += perf_line_of(*call);
    }
    result.push_back({*collection, *cursor, origin});
  }
  return result;
}

/// \return true if \p expr reads one of \p symbols
static bool reads_any(const exprt &expr, const std::set<irep_idt> &symbols)
{
  for(const auto &symbol : find_symbol_identifiers(expr))
  {
    if(symbols.count(symbol) != 0)
      return true;
  }
  return false;
}

std::set<irep_idt> perf_result_dependents(
  const function_contextt &context,
  goto_programt::const_targett call)
{
  std::set<irep_idt> result;
  if(call->call_lhs().is_nil())
    return result;
  const exprt &seed = perf_lhs_root(call->call_lhs());
  if(seed.id() != ID_symbol)
    return result;
  result.insert(to_symbol_expr(seed).get_identifier());
  const auto &body = context.goto_function.body;
  for(bool changed = true; changed;)
  {
    changed = false;
    forall_goto_program_instructions(t, body)
    {
      const exprt *lhs = nullptr;
      bool reads = false;
      if(t->is_assign())
      {
        lhs = &t->assign_lhs();
        reads = reads_any(t->assign_rhs(), result);
      }
      else if(t->is_function_call() && t != call)
      {
        lhs = &t->call_lhs();
        const irep_idt callee = perf_callee_name(t->call_function());
        const function_summaryt *summary = context.body_summary(callee);
        // A search's result is where it stopped in the data, not the
        // distance that another search walked.
        const auto operation = perf_rust_operation(callee, context.ns);
        if(
          (summary != nullptr &&
           summary->cost.cost_class == perf_costt::classt::LINEAR) ||
          (operation.has_value() && operation->kind == perf_rust_opt::WALK))
        {
          continue;
        }
        for(const auto &argument : t->call_arguments())
          reads |= reads_any(argument, result);
      }
      if(lhs == nullptr || lhs->is_nil() || !reads)
        continue;
      const exprt &root = perf_lhs_root(*lhs);
      if(
        root.id() == ID_symbol &&
        result.insert(to_symbol_expr(root).get_identifier()).second)
      {
        changed = true;
      }
    }
  }
  return result;
}

std::vector<perf_cursor_movet> perf_cursor_moves(
  const function_contextt &context,
  const std::vector<goto_programt::const_targett> &instructions,
  const perf_patht &cursor,
  const std::set<irep_idt> &dependents,
  goto_programt::const_targett skip)
{
  std::vector<perf_cursor_movet> result;
  for(const auto &t : instructions)
  {
    if(t == skip)
      continue;
    if(t->is_assign())
    {
      const auto path = context.lvalue_path(t->assign_lhs(), true);
      if(path.has_value() && *path == cursor)
        result.push_back({t, reads_any(t->assign_rhs(), dependents), false});
      continue;
    }
    if(!t->is_function_call())
      continue;
    const function_summaryt *summary =
      context.body_summary(perf_callee_name(t->call_function()));
    if(summary == nullptr)
      continue;
    for(const auto &grown : summary->grown_fields)
    {
      const auto path = caller_path(context, t, grown.first);
      if(!path.has_value() || !(*path == cursor))
        continue;
      // (by a count passed to it: an integer argument computed from the
      // result; a parsed value passed on, such as a number, is not)
      bool by_result = false;
      for(const auto &argument : t->call_arguments())
      {
        by_result |= (argument.type().id() == ID_unsignedbv ||
                      argument.type().id() == ID_signedbv) &&
                     reads_any(argument, dependents);
      }
      result.push_back({t, by_result, true});
      break;
    }
  }
  return result;
}

/// \return true if \p t builds an error result: an assignment to the `Err`
///   variant of a Result, or the conversion of the `?` operator
///   (`FromResidual::from_residual`)
static bool error_result(
  const function_contextt &context,
  const goto_programt::instructiont &t)
{
  if(t.is_assign())
  {
    const exprt &lhs = t.assign_lhs();
    return lhs.id() == ID_member &&
           to_member_expr(lhs).get_component_name() == "Err";
  }
  if(!t.is_function_call() || t.call_function().id() != ID_symbol)
    return false;
  const symbolt *symbol = nullptr;
  if(context.ns.lookup(
       to_symbol_expr(t.call_function()).get_identifier(), symbol))
  {
    return false;
  }
  const std::string &name = id2string(symbol->pretty_name);
  const std::string suffix = "::from_residual";
  return name.size() > suffix.size() &&
         name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/// \return true if every path from \p from to the end of the function
///   builds an error result first (a search on an error path, such as one
///   that measures the token for an error message)
static bool on_error_path(
  const function_contextt &context,
  goto_programt::const_targett from)
{
  const goto_programt &body = context.goto_function.body;
  std::set<unsigned> seen;
  std::vector<goto_programt::const_targett> work{from};
  while(!work.empty())
  {
    const auto t = work.back();
    work.pop_back();
    if(!seen.insert(t->location_number).second)
      continue;
    if(t != from && error_result(context, *t))
      continue;
    if(t->is_end_function())
      return false;
    if(t->is_assume() && t->condition().is_false())
      continue;
    for(const auto &successor : body.get_successors(t))
      work.push_back(successor);
  }
  return true;
}

std::set<std::pair<perf_patht, perf_patht>> perf_consumed_tail_walks(
  const function_contextt &context,
  const std::vector<goto_programt::const_targett> &instructions)
{
  std::set<std::pair<perf_patht, perf_patht>> result;
  for(const auto &t : instructions)
  {
    if(!t->is_function_call())
      continue;
    const auto walks = perf_call_tail_walks(context, t);
    if(walks.empty())
      continue;
    const std::set<irep_idt> dependents = perf_result_dependents(context, t);
    for(const auto &walk : walks)
    {
      for(const auto &move :
          perf_cursor_moves(context, instructions, walk.cursor, dependents, t))
      {
        if(move.by_result)
          result.emplace(walk.collection, walk.cursor);
      }
    }
  }
  return result;
}

std::map<std::pair<perf_patht, perf_patht>, std::string>
perf_own_tail_walks(const function_contextt &context)
{
  std::map<std::pair<perf_patht, perf_patht>, std::string> result;
  const auto &body = context.goto_function.body;
  std::vector<goto_programt::const_targett> all;
  forall_goto_program_instructions(t, body)
    all.push_back(t);
  // A function that advances the cursor to where one of its searches from
  // it stopped is a scanning step: its other searches from the same cursor
  // measure the same token (ron's `identifier` compares two lengths).
  const auto consumed = perf_consumed_tail_walks(context, all);
  for(const auto &t : all)
  {
    if(!t->is_function_call())
      continue;
    const auto walks = perf_call_tail_walks(context, t);
    if(walks.empty() || on_error_path(context, t))
      continue;
    for(const auto &walk : walks)
    {
      if(
        perf_summary_root(walk.collection) && perf_summary_root(walk.cursor) &&
        consumed.count({walk.collection, walk.cursor}) == 0)
      {
        result.emplace(
          std::make_pair(walk.collection, walk.cursor), walk.origin);
      }
    }
  }
  return result;
}
