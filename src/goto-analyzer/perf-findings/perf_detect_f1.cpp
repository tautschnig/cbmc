/*******************************************************************\

Module: Performance findings: F1 resultless iterations

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F1, resultless iterations: a search loop keeps
/// iterating after its only result (a flag set to a constant) is fixed

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

void perf_detectort::detect_f1(const loop_contextt &loop)
{
  // Result flags: variables live after the loop that the loop only assigns
  // constants to, and does not read.
  std::map<irep_idt, exprt> flags;
  std::map<irep_idt, goto_programt::const_targett> flag_sites;
  std::optional<std::string> side_effect;
  std::set<irep_idt> inconsistent;

  for(const auto &t : *loop.loop)
  {
    if(t->is_assign())
    {
      const exprt &lhs = t->assign_lhs();
      if(lhs.id() != ID_symbol)
      {
        if(!side_effect.has_value())
          side_effect = "writes memory: `" + context.to_string(lhs) + "`" +
                        perf_line_of(*t);
        continue;
      }
      const irep_idt &identifier = to_symbol_expr(lhs).identifier();
      if(!live_after(loop, identifier))
        continue;
      const exprt &rhs = skip_typecast(t->assign_rhs());
      if(rhs.is_constant())
      {
        const auto existing = flags.find(identifier);
        if(existing == flags.end())
        {
          flags.emplace(identifier, rhs);
          flag_sites.emplace(identifier, t);
        }
        else if(existing->second != rhs)
          inconsistent.insert(identifier);
      }
      else if(!side_effect.has_value())
      {
        side_effect = "assigns a non-constant value to `" +
                      context.to_string(lhs) +
                      "`, which is used after the "
                      "loop" +
                      perf_line_of(*t);
      }
    }
    else if(t->is_function_call())
    {
      const irep_idt callee = perf_callee_name(t->call_function());
      if(!context.call_effects(t).is_pure())
      {
        if(!side_effect.has_value())
        {
          side_effect = "calls " +
                        (callee.empty() ? std::string{"a function pointer"}
                                        : "`" + id2string(callee) + "`") +
                        perf_line_of(*t) + ", which may have side effects";
        }
        continue;
      }
      const exprt &lhs = t->call_lhs();
      if(lhs.is_nil())
        continue;
      if(
        lhs.id() != ID_symbol ||
        live_after(loop, to_symbol_expr(lhs).identifier()))
      {
        if(!side_effect.has_value())
          side_effect = "the result of `" + call_text(t) +
                        "` is used after "
                        "the loop";
      }
    }
    else if(
      t->is_other() || t->is_start_thread() || t->is_throw() || t->is_catch() ||
      t->is_atomic_begin())
    {
      if(!side_effect.has_value())
        side_effect = "contains an instruction with possible side effects" +
                      perf_line_of(*t);
    }
  }

  // A loop that can also be left through another exit (a `return`, a `goto`
  // past the code after the loop) would behave differently after a `break`.
  std::set<goto_programt::const_targett, goto_programt::target_less_than> exits;
  for(const auto &t : *loop.loop)
  {
    for(const auto &successor : context.goto_function.body.get_successors(t))
    {
      if(!loop.contains(successor))
        exits.insert(successor);
    }
    if(t->is_set_return_value() && !side_effect.has_value())
      side_effect =
        "returns from the function inside the loop" + perf_line_of(*t);
  }
  if(exits.size() > 1 && !side_effect.has_value())
    side_effect = "the loop has more than one exit";

  // Flags that are read in the loop (e.g. in its condition) already change
  // the loop's behaviour; inconsistent flags are not monotone.
  for(auto it = flags.begin(); it != flags.end();)
  {
    bool read =
      inconsistent.count(it->first) != 0 || context.is_dirty(it->first);
    for(const auto &t : *loop.loop)
      read |= perf_reads(*t, it->first);
    if(read)
    {
      flag_sites.erase(it->first);
      it = flags.erase(it);
    }
    else
      ++it;
  }
  if(flags.empty())
    return;

  // Is there an iteration after the flags are set? (No `break` yet.)
  bool continues = false;
  for(const auto &site : flag_sites)
    continues |= continues_iterating(loop, site.second);
  if(!continues)
    return;

  const auto site = flag_sites.begin()->second;
  perf_findingt record = make_record("F1", loop, site);
  record.work.kind = perf_workt::kindt::ITERATIONS;
  std::string assignments;
  std::string condition;
  for(const auto &flag : flags)
  {
    const symbol_exprt symbol = context.ns.lookup(flag.first).symbol_expr();
    assignments += (assignments.empty() ? "`" : ", `") +
                   context.to_string(symbol) + " = " +
                   context.to_string(flag.second) + "`";
    condition += (condition.empty() ? "" : " && ") + context.to_string(symbol) +
                 " == " + context.to_string(flag.second);
  }
  record.operation = assignments;
  if(side_effect.has_value())
  {
    record.reason = *side_effect;
    dropped.push_back(record);
    return;
  }
  record.size_expression =
    "the iterations after " + assignments +
    " have no effect; iterations: " + iterations(loop, {}, "");
  record.fix = flags.size() == 1
                 ? "add `break;` after " + assignments
                 : "add `if(" + condition + ") break;` after the assignments";
  findings.push_back(record);
}
