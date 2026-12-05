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
#include "perf_jvm.h"
#include "perf_library.h"
#include "perf_util.h"

#include <chrono>

/// Loops with more instructions than this are not given to the bounded
/// check.
static const std::size_t max_bmc_loop_instructions = 300;

/// Size (in elements, including the terminator) of the strings used by the
/// bounded check.
static const std::size_t bmc_object_size = 16;

bool perf_detectort::arguments_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  interferencet &why) const
{
  bool result = true;
  for(const auto &argument : call->call_arguments())
  {
    if(!value_invariant(loop, call, argument, call, why))
      result = false;
  }
  return result;
}

perf_detectort::f2_searcht perf_detectort::f2_search(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_traversalt &traversal) const
{
  const auto &arguments = call->call_arguments();
  f2_searcht search;
  for(const auto &traversed : traversal.arguments)
  {
    if(traversed.pointer >= arguments.size())
      continue;
    const exprt &pointer = arguments[traversed.pointer];
    std::optional<exprt> length;
    if(traversed.length.has_value() && *traversed.length < arguments.size())
      length = arguments[*traversed.length];
    // A traversal of an object reached through members of the argument's
    // object (a list in a field) is checked by the members it reads.
    const bool by_fields =
      !traversed.path.empty() || !traversed.link.tag.empty();
    if(!by_fields && small_object(call, pointer, length).value_or(false))
      continue;
    search.any_large = true;

    auto check = [&](interferencet &why)
    {
      if(by_fields)
        return path_traversal_invariant(loop, call, traversed, pointer, why);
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
      search.best = f2_candidatet{&traversed, perf_evidencet::PROVEN, {}};
      break;
    }
    if(search.first_reason.empty())
      search.first_reason = strict.reason;

    interferencet assumed;
    assumed.ignore_unknown_calls = true;
    if(check(assumed))
    {
      if(!search.best.has_value())
      {
        search.best = f2_candidatet{
          &traversed, perf_evidencet::ASSUMED, assumed.assumed_callees};
      }
      continue;
    }
    if(
      strict.direct_writes_only && !traversed.length.has_value() &&
      !search.bmc_argument.has_value())
    {
      search.bmc_argument = traversed.pointer;
    }
  }
  return search;
}

std::optional<perf_detectort::f2_candidatet> perf_detectort::f2_bounded_check(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_traversalt &traversal,
  const f2_searcht &search,
  perf_findingt &record)
{
  // The only obstacles are writes into the traversed object itself. Check
  // whether they change the result of the call.
  // Keep the check cheap: innermost loops of moderate size only.
  const auto &arguments = call->call_arguments();
  bool eligible = !options.get_bool_option("perf-no-bmc") &&
                  call->call_lhs().is_not_nil() && loop.unhandled.empty() &&
                  loop.loop->size() <= max_bmc_loop_instructions;
  for(const auto &other : natural_loops.loop_map)
    eligible &= other.first == loop.header || !loop.contains(other.first);
  const exprt &pointer = skip_typecast(arguments[*search.bmc_argument]);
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
    record.reason = search.first_reason;
    return {};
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
    record.reason = search.first_reason + "; bounded check: " + detail;
    return {};
  }
  const perf_traversed_argumentt *bmc_traversed = nullptr;
  for(const auto &traversed : traversal.arguments)
  {
    if(traversed.pointer == *search.bmc_argument && bmc_traversed == nullptr)
      bmc_traversed = &traversed;
  }
  record.notes.push_back(
    "the loop writes to the traversed object: " + search.first_reason);
  record.notes.push_back(
    "bounded check (result equal in two consecutive iterations from an "
    "arbitrary loop state, objects of up to " +
    std::to_string(bmc_object_size - 1) + " elements): " + detail);
  return f2_candidatet{
    bmc_traversed,
    outcome == perf_bmc_resultt::HOLDS ? perf_evidencet::BOUNDED
                                       : perf_evidencet::UNKNOWN,
    {}};
}

/// \return true if an exit of \p loop depends on the result of \p call: a
///   conditional jump out of the loop whose condition reads the variable
///   that the call assigns, or a local variable assigned from it
static bool exits_on_result(
  const function_contextt &context,
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  const exprt &lhs = call->call_lhs();
  if(lhs.id() != ID_symbol)
    return false;
  std::set<irep_idt> results{to_symbol_expr(lhs).identifier()};
  for(const auto &t : *loop.loop)
  {
    if(
      t->is_assign() && t->assign_lhs().id() == ID_symbol &&
      has_symbol_expr(t->assign_rhs(), *results.begin(), false))
    {
      results.insert(to_symbol_expr(t->assign_lhs()).identifier());
    }
  }
  const auto end = context.goto_function.body.instructions.end();
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    const auto next = std::next(t);
    exits |= next == end || !loop.contains(next);
    if(!exits)
      continue;
    for(const auto &result : results)
    {
      if(has_symbol_expr(t->condition(), result, false))
        return true;
    }
  }
  return false;
}

std::optional<std::string> perf_detectort::f2_search_partner(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_traversed_argumentt &traversed) const
{
  if(!exits_on_result(context, loop, call))
    return {};
  // The variables that hold the call's result (`prev = header` after
  // `header = curl_easy_nextheader(..., prev)`).
  std::set<irep_idt> results;
  if(call->call_lhs().id() == ID_symbol)
    results.insert(to_symbol_expr(call->call_lhs()).identifier());
  for(const auto &t : *loop.loop)
  {
    if(
      t->is_assign() && t->assign_lhs().id() == ID_symbol &&
      skip_typecast(t->assign_rhs()).id() == ID_symbol &&
      results.count(
        to_symbol_expr(skip_typecast(t->assign_rhs())).identifier()) != 0)
    {
      results.insert(to_symbol_expr(t->assign_lhs()).identifier());
    }
  }
  const auto &arguments = call->call_arguments();
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    if(i == traversed.pointer)
      continue;
    const exprt &argument = arguments[i];
    // An iterator passed its previous result (curl-a15c4a7's
    // curl_easy_nextheader) may walk from the start every time: a
    // repeated traversal, not a search of the loop's items.
    const exprt &plain = skip_typecast(argument);
    if(
      plain.id() == ID_symbol &&
      results.count(to_symbol_expr(plain).identifier()) != 0)
    {
      return {};
    }
    interferencet why;
    why.ignore_unknown_calls = true;
    bool changes = !value_invariant(loop, call, argument, call, why);
    if(!changes && argument.type().id() == ID_pointer)
    {
      // `strcmp(line, s)` with `fgets(line, ...)` in the loop.
      interferencet pointee;
      object_interference(loop, call, argument, call, pointee);
      changes = pointee.found;
    }
    if(changes)
      return context.to_string(argument);
  }
  return {};
}

void perf_detectort::detect_f2(
  const loop_contextt &loop,
  goto_programt::const_targett call)
{
  const irep_idt callee = perf_callee_name(call->call_function());
  const perf_traversalt *traversal = context.call_traversal(callee);
  if(traversal == nullptr)
  {
    // A callee that walks a chain, but whose other effects are not known
    // (or write what it reads): only the climbing pattern is reported, as
    // assumed.
    const function_summaryt *summary = context.body_summary(callee);
    if(
      summary != nullptr && !summary->traversal.arguments.empty() &&
      executed_every_iteration(loop, call))
    {
      detect_f2_climb(loop, call, summary->traversal);
    }
    return;
  }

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

  if(detect_f2_climb(loop, call, *traversal))
    return;

  // Are all arguments loop invariant (so that the call can be hoisted)?
  interferencet all_strict;
  const bool all_invariant = arguments_invariant(loop, call, all_strict);
  interferencet all_assumed;
  all_assumed.ignore_unknown_calls = true;
  const bool all_assumed_invariant =
    arguments_invariant(loop, call, all_assumed);

  f2_searcht search = f2_search(loop, call, *traversal);
  if(!search.any_large)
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
      // A search of a collection that the loop does not change, with a
      // key that varies: F6, index the collection once.
      if(search.best.has_value() && f6_search_call(callee, *search.best))
      {
        record.finding_class = "F6";
        f2_report(loop, call, *traversal, *search.best, false, false, record);
        findings.back().size_expression =
          "per iteration: O(size of the " +
          traversed_text(
            *search.best->traversed,
            call->call_arguments()[search.best->traversed->pointer]) +
          "), searched with a key that varies (" + all_assumed.reason + ")";
        findings.back().fix =
          "index the collection once (e.g. a hash table by the key "
          "compared) instead of searching it in every iteration";
        return;
      }
      drop("comparison with an argument that varies: " + all_assumed.reason);
      return;
    }
    if(search.best.has_value() && !all_invariant)
      search.best->evidence = perf_evidencet::ASSUMED;
  }

  if(
    !search.best.has_value() && search.bmc_argument.has_value() &&
    all_assumed_invariant)
  {
    search.best = f2_bounded_check(loop, call, *traversal, search, record);
    if(!search.best.has_value())
    {
      dropped.push_back(record);
      return;
    }
  }

  if(!search.best.has_value())
  {
    drop(search.first_reason);
    return;
  }

  // `while(fgets(line, ...)) if(strcmp(line, user) == 0) return 1;`: the
  // loop compares an item that changes in every iteration and stops at the
  // first match; it searches its own items rather than traversing the
  // same object again (breadth triage A: cron, libsepol, gstreamer).
  if(
    const auto partner = f2_search_partner(loop, call, *search.best->traversed))
  {
    record.not_large = "the call is also passed `" + *partner +
                       "`, which changes in every iteration, and the loop "
                       "stops on its result: a search of the loop's own "
                       "items rather than a repeated traversal";
  }

  f2_report(
    loop,
    call,
    *traversal,
    *search.best,
    all_invariant,
    all_assumed_invariant,
    record);
}

void perf_detectort::f2_report(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_traversalt &traversal,
  const f2_candidatet &candidate,
  bool all_invariant,
  bool all_assumed_invariant,
  perf_findingt &record)
{
  const auto &arguments = call->call_arguments();
  const exprt &pointer = arguments[candidate.traversed->pointer];
  record.evidence = candidate.evidence;
  record.work.kind = perf_workt::kindt::TRAVERSAL;
  record.work.site = call;
  record.work.pointer = pointer;
  if(
    candidate.traversed->length.has_value() &&
    *candidate.traversed->length < arguments.size())
  {
    record.work.length = arguments[*candidate.traversed->length];
  }
  for(const auto &callee_name : candidate.assumed)
  {
    record.notes.push_back(
      "assumes that `" + callee_name + "` does not modify the object `" +
      context.to_string(pointer) + "` points to");
  }
  const perf_effectst effects = context.call_effects(call);
  record.compiler_may_hoist =
    all_invariant && effects.is_pure() && compiler_may_hoist(loop);
  f2_texts(
    loop,
    call,
    traversal,
    *candidate.traversed,
    all_invariant,
    all_assumed_invariant,
    record);
  findings.push_back(record);
}

void perf_detectort::f2_texts(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_traversalt &traversal,
  const perf_traversed_argumentt &traversed,
  bool all_invariant,
  bool all_assumed_invariant,
  perf_findingt &record) const
{
  const exprt &pointer = call->call_arguments()[traversed.pointer];
  const irep_idt callee = perf_callee_name(call->call_function());
  const bool pure = context.call_effects(call).is_pure();
  const std::string object = traversed_text(traversed, pointer);
  record.size_expression =
    "per iteration: O(size of the " + object +
    "); iterations: " + iterations(loop, call, record.operation);
  if(!traversed.path.empty() || !traversed.link.tag.empty())
  {
    record.notes.push_back(
      "`" + id2string(callee) + "` reads the " + object +
      " (from its summary)");
  }
  if(traversal.list)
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
}

std::string perf_detectort::traversed_text(
  const perf_traversed_argumentt &traversed,
  const exprt &pointer) const
{
  if(traversed.path.empty())
  {
    return std::string{traversed.list ? "list `" : "object `"} +
           context.to_string(pointer) + "` points to";
  }
  perf_patht path;
  path.steps = traversed.path;
  if(
    !path.steps.empty() && path.steps.back().dereference &&
    path.steps.back().field.tag.empty())
  {
    path.steps.pop_back();
  }
  std::string root = context.to_string(pointer);
  if(root.find_first_of(" +-*&()[]") != std::string::npos)
    root = "(" + root + ")";
  return std::string{traversed.list ? "list at `" : "object at `"} +
         path.to_string(root) + "`";
}

bool perf_detectort::path_traversal_invariant(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_traversed_argumentt &traversed,
  const exprt &pointer,
  interferencet &why) const
{
  if(!value_invariant(loop, call, pointer, call, why))
    return false;
  field_interference(loop, traversed.read_fields, &pointer, call, {}, why);
  if(why.found || !traversed.reads_untyped)
    return !why.found;
  // Untyped data reached through the members (e.g. the strings of a list):
  // any untyped write through a pointer that may point anywhere may change
  // it.
  for(const auto &t : loop.memory_writes)
  {
    const exprt &lhs = t->is_assign() ? t->assign_lhs() : t->call_lhs();
    const exprt &root = perf_lhs_root(lhs);
    if(
      context.typed_member(lhs).has_value() || root.id() != ID_dereference ||
      private_locals_only(t, to_dereference_expr(root).pointer()))
    {
      continue;
    }
    why.add(
      "`" + context.to_string(lhs) + "`" + perf_line_of(*t) +
        " may write data the traversal reads",
      false);
    return false;
  }
  for(const auto &t : loop.calls)
  {
    if(t == call)
      continue;
    const irep_idt callee = perf_callee_name(t->call_function());
    const perf_effectst effects = context.call_effects(t);
    if(effects.unknown)
      continue; // handled by field_interference
    // The writes through arguments that perf_jvm_lower gives methods of the
    // Java platform without a model are an assumption: with --perf-recall, a
    // call that is not passed the traversed object is taken to leave it
    // alone, as a call with unknown effects is.
    if(
      why.ignore_unknown_calls && context.jvm &&
      perf_jvm_platform_method(callee) && !passes_object(t, pointer))
    {
      why.assumed_callees.insert(id2string(callee));
      continue;
    }
    bool writes = effects.untyped_writes_anywhere;
    const auto &arguments = t->call_arguments();
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      // JVM references are typed: only a write through a reference to the
      // traversed object can change the data it reaches
      writes |= effects.written_arguments.count(i) != 0 &&
                arguments[i].type().id() == ID_pointer &&
                (context.jvm ? context.may_alias(t, arguments[i], pointer)
                             : !private_locals_only(t, arguments[i]));
    }
    if(writes)
    {
      why.add(
        "`" + id2string(callee) + "`" + perf_line_of(*t) +
          " may write data the traversal reads",
        false);
      return false;
    }
  }
  return true;
}

bool perf_detectort::detect_f2_climb(
  const loop_contextt &loop,
  goto_programt::const_targett call,
  const perf_traversalt &traversal)
{
  // `while(cur) { f(cur); cur = cur->parent; }` where f walks from its
  // argument via `parent`: each iteration walks the rest of the chain.
  const auto &arguments = call->call_arguments();
  for(const auto &traversed : traversal.arguments)
  {
    if(
      !traversed.list || traversed.link.tag.empty() ||
      !traversed.path.empty() || traversed.pointer >= arguments.size())
    {
      continue;
    }
    const exprt &cursor = skip_typecast(arguments[traversed.pointer]);
    if(cursor.id() != ID_symbol)
      continue;
    // The loop advances the cursor one link at a time, and only so (a loop
    // that continues from where the callee's walk stopped is linear).
    bool climbs = false;
    bool other = false;
    for(const auto &t : *loop.loop)
    {
      const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                         : t->is_function_call() ? &t->call_lhs()
                                                 : nullptr;
      if(lhs == nullptr || *lhs != cursor)
        continue;
      if(!t->is_assign())
      {
        other = true;
        continue;
      }
      const exprt &rhs = skip_typecast(t->assign_rhs());
      if(
        rhs.id() == ID_member &&
        to_member_expr(rhs).struct_op().id() == ID_dereference &&
        skip_typecast(
          to_dereference_expr(to_member_expr(rhs).struct_op()).pointer()) ==
          cursor &&
        perf_member_field(rhs, context.ns) == traversed.link)
      {
        climbs = true;
      }
      else
        other = true;
    }
    if(!climbs || other)
      continue;
    perf_findingt record = make_record("F2", loop, call);
    interferencet why;
    why.ignore_unknown_calls = true;
    field_interference(loop, {traversed.link}, nullptr, call, {}, why);
    // The callee itself must not change the chain.
    const perf_effectst effects = context.call_effects(call);
    if(!effects.unknown)
    {
      for(const auto &written : effects.written_fields)
      {
        if(context.type_facts.overlaps(written, traversed.link))
          why.add("the callee writes `" + written.to_string() + "`", false);
      }
    }
    if(why.found)
    {
      record.reason = "the chain may change: " + why.reason;
      dropped.push_back(record);
      return true;
    }
    if(effects.unknown || !why.assumed_callees.empty())
    {
      record.evidence = perf_evidencet::ASSUMED;
      if(effects.unknown)
        why.assumed_callees.insert(
          id2string(perf_callee_name(call->call_function())));
      for(const auto &name : why.assumed_callees)
      {
        record.notes.push_back(
          "assumes that `" + name + "` does not change the chain");
      }
    }
    const std::string link = id2string(traversed.link.member);
    record.size_expression =
      "each iteration walks the rest of the chain from `" +
      context.to_string(cursor) + "` via `" + link +
      "`, which the loop follows itself: O(n^2) for a chain of n";
    record.fix =
      "walk the chain once, or remember what the walk found for the part "
      "already visited";
    record.notes.push_back(
      "`" + id2string(perf_callee_name(call->call_function())) +
      "` walks its argument " + std::to_string(traversed.pointer + 1) +
      " via `" + link + "` (from its summary)");
    findings.push_back(record);
    return true;
  }
  return false;
}
