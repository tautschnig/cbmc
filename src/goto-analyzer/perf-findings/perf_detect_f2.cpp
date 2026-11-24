/*******************************************************************\

Module: Performance findings: F2 redundant traversal

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: F2, redundant traversal: a loop calls, in every
/// iteration, a function whose cost is linear in the size of an object that
/// the loop does not modify

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/options.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include "perf_bmc_check.h"
#include "perf_detector.h"
#include "perf_library.h"
#include "perf_util.h"

#include <chrono>

/// Loops with more instructions than this are not given to the bounded
/// check.
static const std::size_t max_bmc_loop_instructions = 300;

/// Size (in elements, including the terminator) of the strings used by the
/// bounded check.
static const std::size_t bmc_object_size = 16;

void perf_detectort::detect_f2(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  const irep_idt callee = perf_callee_name(call->call_function());
  const perf_traversalt *traversal = context.call_traversal(callee);
  if(traversal == nullptr)
    return;
  const auto &arguments = call->call_arguments();

  perf_findingt record = make_record("F2", loop, call);
  auto drop = [this, &record](const std::string &reason)
  {
    record.reason = reason;
    dropped.push_back(record);
  };

  if(!executed_every_iteration(loop, call))
  {
    drop("not executed in every iteration");
    return;
  }

  // Are all arguments loop invariant (so that the call can be hoisted)?
  interferencet all_strict;
  bool all_invariant = true;
  for(const auto &argument : arguments)
  {
    if(!value_invariant(loop, call, argument, call, all_strict))
      all_invariant = false;
  }
  interferencet all_assumed;
  all_assumed.ignore_unknown_calls = true;
  bool all_assumed_invariant = true;
  for(const auto &argument : arguments)
  {
    if(!value_invariant(loop, call, argument, call, all_assumed))
      all_assumed_invariant = false;
  }

  struct candidatet
  {
    std::size_t argument;
    perf_evidencet evidence;
    std::set<std::string> assumed;
  };
  std::optional<candidatet> best;
  std::string first_reason;
  bool any_large = false;
  std::optional<interferencet> bmc_candidate;
  std::optional<std::size_t> bmc_argument;

  for(const auto &traversed : traversal->arguments)
  {
    // A traversal of an object reached through members of the argument's
    // object (a list in a field) cannot be checked against the argument's
    // object.
    if(traversed.pointer >= arguments.size() || !traversed.path.empty())
      continue;
    const exprt &pointer = arguments[traversed.pointer];
    std::optional<exprt> length;
    if(traversed.length.has_value() && *traversed.length < arguments.size())
      length = arguments[*traversed.length];
    if(small_object(call, pointer, length).value_or(false))
      continue;
    any_large = true;

    auto check = [&](interferencet &why)
    {
      bool ok = value_invariant(loop, call, pointer, call, why);
      if(ok && length.has_value())
        ok = value_invariant(loop, call, *length, call, why);
      if(ok)
      {
        object_interference(loop, call, pointer, call, why);
        ok = !why.found;
      }
      return ok;
    };

    interferencet strict;
    if(check(strict))
    {
      best = candidatet{traversed.pointer, perf_evidencet::PROVEN, {}};
      break;
    }
    if(first_reason.empty())
      first_reason = strict.reason;

    interferencet assumed;
    assumed.ignore_unknown_calls = true;
    if(check(assumed))
    {
      if(!best.has_value())
      {
        best = candidatet{
          traversed.pointer, perf_evidencet::ASSUMED, assumed.assumed_callees};
      }
      continue;
    }
    if(
      strict.direct_writes_only && !traversed.length.has_value() &&
      !bmc_candidate.has_value())
    {
      bmc_candidate = strict;
      bmc_argument = traversed.pointer;
    }
  }

  if(!any_large)
  {
    drop("the traversed objects have a small constant size");
    return;
  }

  if(traversal->comparison)
  {
    // A comparison stops at the first difference: it is only redundant if
    // its result is invariant.
    if(!all_assumed_invariant)
    {
      drop("comparison with an argument that varies: " + all_assumed.reason);
      return;
    }
    if(best.has_value() && !all_invariant)
      best->evidence = perf_evidencet::ASSUMED;
  }

  if(!best.has_value() && bmc_candidate.has_value() && all_assumed_invariant)
  {
    // The only obstacles are writes into the traversed object itself. Check
    // whether they change the result of the call.
    // Keep the check cheap: innermost loops of moderate size only.
    bool eligible = !options.get_bool_option("perf-no-bmc") &&
                    call->call_lhs().is_not_nil() && loop.unhandled.empty() &&
                    loop.loop->size() <= max_bmc_loop_instructions;
    for(const auto &other : natural_loops.loop_map)
      eligible &= other.first == loop.header || !loop.contains(other.first);
    const exprt &pointer = skip_typecast(arguments[*bmc_argument]);
    eligible &= pointer.id() == ID_symbol;
    for(const auto &t : loop.calls)
    {
      if(t == call)
        continue;
      const perf_effectst effects = context.call_effects(t);
      eligible &= !effects.unknown && effects.written_arguments.empty() &&
                  !effects.written_arguments_from.has_value();
    }
    if(!eligible)
    {
      drop(first_reason);
      return;
    }
    perf_same_result_queryt query{
      context.function_id,
      loop.header,
      {loop.loop->begin(), loop.loop->end()},
      call,
      to_symbol_expr(pointer),
      bmc_object_size,
      bmc_object_size + 2};
    std::string detail;
    const auto start = std::chrono::steady_clock::now();
    const perf_bmc_resultt outcome =
      perf_check_same_result(goto_model, query, message_handler, detail);
    bmc_seconds +=
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
        .count();
    ++bmc_checks;
    if(outcome == perf_bmc_resultt::FAILS)
    {
      drop(first_reason + "; bounded check: " + detail);
      return;
    }
    best = candidatet{
      *bmc_argument,
      outcome == perf_bmc_resultt::HOLDS ? perf_evidencet::BOUNDED
                                         : perf_evidencet::UNKNOWN,
      {}};
    record.notes.push_back(
      "the loop writes to the traversed object: " + first_reason);
    record.notes.push_back(
      "bounded check (result equal in two consecutive iterations from an "
      "arbitrary loop state, objects of up to " +
      std::to_string(bmc_object_size - 1) + " elements): " + detail);
  }

  if(!best.has_value())
  {
    drop(first_reason);
    return;
  }

  const exprt &pointer = arguments[best->argument];
  record.evidence = best->evidence;
  for(const auto &callee_name : best->assumed)
  {
    record.notes.push_back(
      "assumes that `" + callee_name + "` does not modify the object `" +
      context.to_string(pointer) + "` points to");
  }
  record.size_expression =
    "per iteration: O(size of the object `" + context.to_string(pointer) +
    "` points to); iterations: " + iterations(loop, call, record.operation);
  // The callee may write memory other than what it traverses (a cache of
  // its result, say): then the call cannot simply be hoisted.
  const bool pure = context.call_effects(call).is_pure();
  record.compiler_may_hoist = all_invariant && pure && compiler_may_hoist(loop);
  if(traversal->list)
  {
    record.fix = all_invariant && pure
                   ? "compute `" + record.operation + "` once before the loop"
                   : "keep the list in a structure with "
                     "constant-time access, or cache what the "
                     "loop looks up";
  }
  else if(all_assumed_invariant && pure)
  {
    record.fix = "hoist `" + record.operation +
                 "` out of the loop: its result does not change between "
                 "iterations";
  }
  else
  {
    record.fix =
      "precompute a lookup structure (e.g. a table or index) for "
      "the object `" +
      context.to_string(pointer) +
      "` points to, instead of scanning it in every iteration";
  }
  findings.push_back(record);
}
