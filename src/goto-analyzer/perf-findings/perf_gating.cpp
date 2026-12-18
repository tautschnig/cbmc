/*******************************************************************\

Module: Performance findings: size gating

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: size gating

#include "perf_gating.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/string_constant.h>

#include <bound-analysis/loop_bounds.h>

#include "perf_library.h"
#include "perf_util.h"

#include <algorithm>
#include <chrono>
#include <functional>

std::string as_string(perf_size_categoryt category)
{
  switch(category)
  {
  case perf_size_categoryt::LARGE:
    return "large";
  case perf_size_categoryt::SMALL:
    return "small";
  case perf_size_categoryt::UNKNOWN:
    return "unknown";
  }
  UNREACHABLE;
}

/// \return \p items joined by "; "
static std::string join_text(const std::vector<std::string> &items)
{
  std::string result;
  for(const auto &item : items)
    result += (result.empty() ? "" : "; ") + item;
  return result;
}

perf_quantityt
perf_quantity_of(const perf_provenancet &provenance, const std::string &text)
{
  perf_quantityt result;
  result.text = text;
  if(provenance.input)
  {
    result.category = perf_size_categoryt::LARGE;
    result.evidence = provenance.input_evidence;
  }
  else if(provenance.unknown || !provenance.parameters.empty())
  {
    result.category = perf_size_categoryt::UNKNOWN;
    result.evidence = provenance.unknown_evidence;
    result.reason = text + " depends on " +
                    (provenance.unknown_evidence.empty()
                       ? std::string{"values of unknown provenance"}
                       : join_text(provenance.unknown_evidence));
  }
  else
  {
    result.category = perf_size_categoryt::SMALL;
    result.evidence = provenance.small_evidence;
    result.reason = text + " depends only on " +
                    (provenance.small_evidence.empty()
                       ? std::string{"constants"}
                       : join_text(provenance.small_evidence));
  }
  return result;
}

perf_gatingt::perf_gatingt(
  const goto_modelt &goto_model,
  const namespacet &ns,
  perf_gating_optionst options,
  message_handlert &message_handler)
  : goto_model{goto_model},
    ns{ns},
    options{std::move(options)},
    message_handler{message_handler},
    input{
      goto_model,
      ns,
      this->options.exported_functions.has_value()
        ? &*this->options.exported_functions
        : nullptr}
{
}

perf_gatingt::~perf_gatingt() = default;

loop_bound_analysist &perf_gatingt::bound_analysis()
{
  if(!bounds)
  {
    loop_bound_optionst bound_options;
    bound_options.time_budget_seconds = options.bound_time_budget;
    bound_options.max_transitions = options.bound_max_transitions;
    bound_options.max_contextualized_transitions =
      options.bound_max_transitions;
    bound_options.path_sensitive = options.bound_path_sensitive;
    bound_options.its.max_paths = options.bound_max_paths;
    bound_options.its.max_seconds = options.bound_its_seconds;
    bounds = std::make_unique<loop_bound_analysist>(
      goto_model, bound_options, message_handler);
  }
  return *bounds;
}

std::optional<std::string>
perf_gatingt::skip_bounds(const irep_idt &function) const
{
  if(bounded_functions.count(function) != 0)
    return {};
  const auto f = goto_model.goto_functions.function_map.find(function);
  if(f == goto_model.goto_functions.function_map.end())
    return std::string{"no body"};
  const std::size_t size = f->second.body.instructions.size();
  if(size > options.bound_max_instructions)
  {
    return "the loop bound analysis is not run on functions of more than " +
           std::to_string(options.bound_max_instructions) + " instructions (" +
           std::to_string(size) + ")";
  }
  if(bound_seconds >= options.bound_total_seconds)
    return std::string{"the time budget of the loop bound analysis is used up"};
  return {};
}

void perf_gatingt::record_bound_time(
  const irep_idt &function,
  std::chrono::steady_clock::time_point start)
{
  const double seconds =
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
  ++bound_functions;
  bound_seconds += seconds;
  messaget log{message_handler};
  log.debug() << "perf-findings: loop bounds of " << function << " in "
              << seconds << " s" << messaget::eom;
}

perf_provenancet perf_gatingt::substitute(
  const perf_provenancet &callee_provenance,
  goto_programt::const_targett call,
  const irep_idt &caller)
{
  perf_provenancet result = callee_provenance;
  result.parameters.clear();
  const auto &arguments = call->call_arguments();
  for(const auto p : callee_provenance.parameters)
  {
    if(p < arguments.size())
      result.join(input.evaluate(caller, arguments[p]));
    else
      result.join(perf_provenancet::make_unknown("a missing argument"));
  }
  return input.resolve(caller, result);
}

perf_quantityt perf_gatingt::classify_bound(
  const irep_idt &function,
  const bound_exprt &bound,
  const std::map<irep_idt, bound_symbolt> &symbols,
  std::optional<goto_programt::const_targett> call,
  const irep_idt &caller)
{
  const std::string text = "at most " + bound.to_string() + " iterations (" +
                           complexity_class(bound) + ")";
  if(bound.is_infinity())
  {
    perf_quantityt result;
    result.text = text;
    result.reason = "no bound";
    return result;
  }
  if(const auto constant = bound.constant_value())
  {
    perf_quantityt result;
    result.text = text;
    if(*constant <= options.small_size)
    {
      result.category = perf_size_categoryt::SMALL;
      result.reason =
        "at most " + integer2string(*constant) + " iterations (loop bounds)";
    }
    else
    {
      result.reason = "the constant bound " + integer2string(*constant) +
                      " exceeds the small threshold";
    }
    return result;
  }
  std::vector<std::string> norms;
  std::function<perf_provenancet(const bound_exprt &)> walk;
  auto factor_provenance = [&](const bound_factort &factor) -> perf_provenancet
  {
    switch(factor.kind())
    {
    case bound_factort::kindt::SYMBOL:
    {
      const auto symbol = symbols.find(factor.name());
      if(symbol == symbols.end() || symbol->second.value.is_nil())
      {
        return perf_provenancet::make_unknown(
          "the norm `" +
          (symbol == symbols.end() ? id2string(factor.name())
                                   : symbol->second.norm) +
          "` has no C expression");
      }
      perf_provenancet p = input.evaluate(function, symbol->second.value);
      p = call.has_value() ? substitute(p, *call, caller)
                           : input.resolve(function, p);
      norms.push_back("`" + symbol->second.norm + "`: " + p.to_string());
      return p;
    }
    case bound_factort::kindt::MIN:
    {
      // A minimum is bounded by each operand.
      perf_provenancet joined;
      for(const auto &op : factor.operands())
      {
        const perf_provenancet p = walk(op);
        if(p.is_small())
          return p;
        joined.join(p);
      }
      return joined;
    }
    case bound_factort::kindt::MAX:
    case bound_factort::kindt::FLOOR_DIV:
    {
      perf_provenancet joined;
      for(const auto &op : factor.operands())
        joined.join(walk(op));
      return joined;
    }
    }
    UNREACHABLE;
  };
  walk = [&](const bound_exprt &e) -> perf_provenancet
  {
    perf_provenancet result;
    if(e.is_infinity())
      return perf_provenancet::make_unknown("no bound");
    for(const auto &monomial : e.polynomial())
    {
      for(const auto &factor : monomial.first)
        result.join(factor_provenance(factor.first));
    }
    return result;
  };
  perf_quantityt result = perf_quantity_of(walk(bound), text);
  if(!norms.empty())
    result.evidence.push_back("norms: " + join_text(norms));
  return result;
}

std::optional<perf_quantityt> perf_gatingt::loop_bound_size(
  const function_contextt &context,
  const loop_contextt &loop)
{
  if(!options.loop_bounds)
    return {};
  if(const auto skip = skip_bounds(context.function_id))
  {
    perf_quantityt unknown;
    unknown.reason = *skip;
    return unknown;
  }
  loop_bound_analysist &analysis = bound_analysis();
  const auto start = std::chrono::steady_clock::now();
  const bool first = bounded_functions.insert(context.function_id).second;
  if(first)
    analysis.set_max_seconds(options.bound_total_seconds - bound_seconds);
  const loop_boundt *bound =
    analysis.loop_bound(context.function_id, loop.header);
  const function_boundst &function = analysis.analyse(context.function_id);
  if(first)
    record_bound_time(context.function_id, start);
  perf_quantityt unknown;
  if(bound == nullptr)
  {
    unknown.reason =
      "the loop bound analysis did not analyse the loop" +
      (function.error.empty() ? std::string{} : " (" + function.error + ")");
    return unknown;
  }
  std::vector<std::string> reasons;
  if(bound->is_bounded())
  {
    perf_quantityt result = classify_bound(
      context.function_id, bound->bound, function.symbols, {}, {});
    if(result.category != perf_size_categoryt::UNKNOWN)
      return result;
    reasons.push_back(result.reason);
  }
  else if(!bound->reason.empty())
    reasons.push_back("no loop bound: " + bound->reason);
  if(
    bound->per_entry_bound.has_value() &&
    !bound->per_entry_bound->is_infinity())
  {
    perf_quantityt result = classify_bound(
      context.function_id,
      *bound->per_entry_bound,
      bound->per_entry_symbols,
      {},
      {});
    result.text += " per entry of the loop";
    if(result.category != perf_size_categoryt::UNKNOWN)
      return result;
    reasons.push_back("per entry of the loop: " + result.reason);
  }
  unknown.reason = join_text(reasons);
  return unknown;
}

/// How a loop changes a variable.
enum class loop_changet
{
  /// Not assigned in the loop.
  INVARIANT,
  /// Only advanced: `v = v + e`, `v = v - e`, `v = v->next`.
  PROGRESS,
  /// Assigned the result of a call (an iterator or a read).
  CALL,
  /// Assigned otherwise.
  OTHER
};

/// \return how \p loop changes variable \p identifier; for CALL, the call
///   is stored in \p call
static loop_changet loop_change(
  const loop_contextt &loop,
  const irep_idt &identifier,
  std::optional<goto_programt::const_targett> &call)
{
  if(
    loop.assigned.count(identifier) == 0 &&
    loop.partially_assigned.count(identifier) == 0)
  {
    return loop.declared.count(identifier) != 0 ? loop_changet::OTHER
                                                : loop_changet::INVARIANT;
  }
  bool progress = false;
  for(const auto &t : *loop.loop)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    if(lhs == nullptr)
      continue;
    const exprt &root = perf_lhs_root(*lhs);
    if(
      root.id() != ID_symbol || to_symbol_expr(root).identifier() != identifier)
    {
      continue;
    }
    if(lhs->id() != ID_symbol)
      return loop_changet::OTHER;
    if(t->is_function_call())
    {
      call = t;
      continue;
    }
    const exprt &rhs = skip_typecast(t->assign_rhs());
    const symbol_exprt &self = to_symbol_expr(*lhs);
    if(rhs.id() == ID_symbol)
    {
      // A copy of the result of a call in the loop (`rc = (int)result`).
      const irep_idt &source = to_symbol_expr(rhs).identifier();
      std::optional<goto_programt::const_targett> source_call;
      for(const auto &u : loop.calls)
      {
        if(
          u->call_lhs().id() == ID_symbol &&
          to_symbol_expr(u->call_lhs()).identifier() == source)
        {
          source_call = u;
        }
      }
      if(source_call.has_value())
      {
        call = source_call;
        continue;
      }
    }
    if(
      (rhs.id() == ID_plus || rhs.id() == ID_minus) &&
      rhs.operands().size() == 2 &&
      (skip_typecast(rhs.operands()[0]) == self ||
       skip_typecast(rhs.operands()[1]) == self))
    {
      progress = true;
    }
    else if(
      rhs.id() == ID_member &&
      to_member_expr(rhs).struct_op().id() == ID_dereference &&
      skip_typecast(
        to_dereference_expr(to_member_expr(rhs).struct_op()).pointer()) == self)
    {
      progress = true;
    }
    else
      return loop_changet::OTHER;
  }
  if(call.has_value())
    return progress ? loop_changet::OTHER : loop_changet::CALL;
  return progress ? loop_changet::PROGRESS : loop_changet::OTHER;
}

/// \return \p condition as a relation (op, lhs, rhs) with negations pushed
///   into the relation, if it is one; a pointer or integer `v` used as a
///   truth value is `v != 0`
static std::optional<std::tuple<irep_idt, exprt, exprt>>
as_relation(const exprt &condition)
{
  static const std::map<irep_idt, irep_idt> negation = {
    {ID_equal, ID_notequal},
    {ID_notequal, ID_equal},
    {ID_lt, ID_ge},
    {ID_ge, ID_lt},
    {ID_le, ID_gt},
    {ID_gt, ID_le}};
  const exprt &c = skip_typecast(condition);
  if(c.id() == ID_not)
  {
    const auto inner = as_relation(to_not_expr(c).op());
    if(!inner.has_value())
      return {};
    return std::make_tuple(
      negation.at(std::get<0>(*inner)),
      std::get<1>(*inner),
      std::get<2>(*inner));
  }
  if(negation.count(c.id()) != 0)
  {
    return std::make_tuple(
      c.id(),
      skip_typecast(to_binary_expr(c).lhs()),
      skip_typecast(to_binary_expr(c).rhs()));
  }
  if(c.type().id() != ID_bool)
    return std::make_tuple(irep_idt{ID_notequal}, c, exprt{});
  return {};
}

/// \return the value of \p e if it is an integer or null pointer constant
static std::optional<mp_integer> constant_value(const exprt &e)
{
  if(e.is_nil())
    return mp_integer{0};
  const exprt &x = skip_typecast(e);
  if(!x.is_constant())
    return {};
  if(x.type().id() == ID_pointer)
  {
    if(x.is_zero() || to_constant_expr(x).is_null_pointer())
      return mp_integer{0};
    return {};
  }
  return numeric_cast<mp_integer>(x);
}

/// \return true if \p e reads memory (through a pointer or an array)
static bool reads_memory(const exprt &e)
{
  if(e.id() == ID_dereference || e.id() == ID_index || e.id() == ID_member)
    return true;
  for(const auto &op : e.operands())
  {
    if(reads_memory(op))
      return true;
  }
  return false;
}

perf_provenancet perf_gatingt::exit_provenance(
  const function_contextt &context,
  const loop_contextt &loop,
  const exprt &condition,
  bool &small_sequence)
{
  const exprt &c = skip_typecast(condition);
  if(c.id() == ID_or)
  {
    // Each disjunct is an exit of its own.
    perf_provenancet result;
    for(const auto &op : c.operands())
    {
      const perf_provenancet p =
        exit_provenance(context, loop, op, small_sequence);
      if(p.input)
        return p;
      result.join(p);
    }
    return result;
  }
  const std::string text = "the exit `" + context.to_string(condition) + "`";
  const auto relation = as_relation(c);
  if(!relation.has_value())
  {
    return perf_provenancet::make_unknown(text + " is not a comparison");
  }
  const irep_idt op = std::get<0>(*relation);
  // Which side changes in the loop.
  auto changes = [&](
                   const exprt &side,
                   loop_changet &kind,
                   std::optional<goto_programt::const_targett> &call)
  {
    kind = loop_changet::INVARIANT;
    for(const auto &id : find_symbol_identifiers(side))
    {
      const loop_changet k = loop_change(loop, id, call);
      if(k != loop_changet::INVARIANT)
        kind = kind == loop_changet::INVARIANT ? k : loop_changet::OTHER;
    }
    return kind != loop_changet::INVARIANT;
  };
  const exprt &a = std::get<1>(*relation);
  const exprt &b = std::get<2>(*relation);
  loop_changet a_kind;
  loop_changet b_kind;
  std::optional<goto_programt::const_targett> a_call;
  std::optional<goto_programt::const_targett> b_call;
  const bool a_changes = changes(a, a_kind, a_call);
  const bool b_changes = b.is_not_nil() && changes(b, b_kind, b_call);
  if(a_changes == b_changes)
  {
    // `ctx->pos < ctx->len`, where a callee advances the position: the
    // bound is the object's size.
    if(
      !a_changes && op != ID_equal && op != ID_notequal && reads_memory(c) &&
      (!loop.calls.empty() || !loop.memory_writes.empty()))
    {
      perf_provenancet p = input.evaluate_resolved(context.function_id, c);
      p.small_evidence.clear();
      return p;
    }
    return perf_provenancet::make_unknown(
      text + " compares values that both change, or neither");
  }
  const exprt &moving = a_changes ? a : b;
  const exprt &bound = a_changes ? b : a;
  const loop_changet kind = a_changes ? a_kind : b_kind;
  const auto k = constant_value(bound);
  if(!k.has_value())
  {
    // `i < n`, `i == n`, `p < end`: the bound is the invariant side.
    if(kind != loop_changet::PROGRESS)
    {
      return perf_provenancet::make_unknown(
        text + " does not compare a counter or cursor");
    }
    return input.evaluate_resolved(context.function_id, bound);
  }
  // A comparison with a constant.
  const exprt &m = skip_typecast(moving);
  if(kind == loop_changet::CALL)
  {
    // The end of a sequence of results (0, NULL, EOF, a negative value):
    // an iterator or a read; otherwise a retry or a status test. A read
    // that returns fewer items than requested (`read(fd, &c, 1) != 1`,
    // `fread(b, 4, 1, f) != 1`) has reached the end of its input.
    static const std::set<irep_idt> counted_reads = {
      "read",
      "__read_chk",
      "pread",
      "pread64",
      "readv",
      "fread",
      "fread_unlocked",
      "__fread_chk",
      "__fread_unlocked_chk",
      "recv",
      "__recv_chk",
      "recvfrom",
      "__recvfrom_chk",
      "safe_read",
      "full_read"};
    const auto &call = a_changes ? a_call : b_call;
    // (without the suffix `$link<n>` of goto-cc's linker: the fortified
    // inline `read` of each translation unit is a function of its own)
    const std::string callee =
      call.has_value() && (*call)->is_function_call()
        ? id2string(perf_callee_name((*call)->call_function()))
        : std::string{};
    const bool short_read =
      op == ID_notequal && *k >= 1 &&
      counted_reads.count(callee.substr(0, callee.find("$link"))) != 0;
    const bool end = (op == ID_equal && (*k == 0 || *k == -1)) ||
                     (op == ID_le && *k == 0) ||
                     (op == ID_lt && (*k == 0 || *k == 1)) || short_read;
    if(!end)
    {
      return perf_provenancet::make_unknown(
        text + " tests a result against a status");
    }
    perf_provenancet p = input.evaluate_resolved(context.function_id, m);
    if(p.is_small() && p.command_line)
    {
      // A sequence that depends only on the command line (getopt): the
      // loop ends with it. Results that depend only on constants are not
      // evidence: `if(!q)` after `q = realloc(p, ...)` tests for a failure.
      small_sequence = true;
      return p;
    }
    p.small_evidence.clear();
    return p;
  }
  if(kind == loop_changet::PROGRESS && *k == 0 && (op == ID_equal))
  {
    // A cursor reaching NULL, or the terminator of a string.
    perf_provenancet p = input.evaluate_resolved(context.function_id, m);
    p.small_evidence.clear();
    return p;
  }
  if(kind == loop_changet::PROGRESS)
  {
    // `i < 100`: a constant bound (the loop bound analysis should find it).
    return perf_provenancet::make_small("a constant bound");
  }
  return perf_provenancet::make_unknown(
    text + " does not compare a counter or cursor");
}

perf_quantityt perf_gatingt::exit_size(
  const function_contextt &context,
  const loop_contextt &loop)
{
  perf_quantityt result;
  std::vector<std::string> reasons;
  std::optional<perf_provenancet> small;
  const goto_programt &body = context.goto_function.body;
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition() || t->condition().is_true())
      continue;
    bool target_exits = false;
    for(const auto &target : t->targets)
      target_exits |= !loop.contains(target);
    const auto next = std::next(t);
    const bool fallthrough_exits =
      next != body.instructions.end() && !loop.contains(next);
    if(target_exits == fallthrough_exits)
      continue;
    const exprt condition = simplify_expr(
      target_exits ? t->condition() : exprt{not_exprt{t->condition()}},
      context.ns);
    bool small_sequence = false;
    const perf_provenancet provenance =
      exit_provenance(context, loop, condition, small_sequence);
    if(small_sequence && provenance.is_small())
      small = provenance;
    if(provenance.input)
    {
      result.category = perf_size_categoryt::LARGE;
      result.text =
        condition.id() == ID_not
          ? "while `" + context.to_string(to_not_expr(condition).op()) + "`"
          : "until `" + context.to_string(condition) + "`";
      result.evidence = provenance.input_evidence;
      return result;
    }
    if(!provenance.is_small())
    {
      for(const auto &why : provenance.unknown_evidence)
        reasons.push_back(why);
    }
  }
  if(small.has_value())
  {
    // The loop ends with a sequence of results that depends only on the
    // command line (the options that getopt returns).
    result.category = perf_size_categoryt::SMALL;
    result.text = "the length of a sequence of results";
    result.evidence = small->small_evidence;
    result.reason = "the loop ends with a sequence that depends only on " +
                    join_text(small->small_evidence);
    return result;
  }
  result.text = "unknown";
  result.reason = reasons.empty() ? std::string{"no exit depends on the input"}
                                  : join_text(reasons);
  return result;
}

perf_quantityt perf_gatingt::trip_count(
  const function_contextt &context,
  const loop_contextt &loop,
  const std::optional<mp_integer> &constant_trip_count)
{
  const auto key =
    std::make_pair(context.function_id, loop.header->location_number);
  const auto cached = trip_counts.find(key);
  if(cached != trip_counts.end())
    return cached->second;
  perf_quantityt result;
  if(
    constant_trip_count.has_value() &&
    *constant_trip_count <= options.small_size)
  {
    result.category = perf_size_categoryt::SMALL;
    result.text = "at most " + integer2string(*constant_trip_count) +
                  " iterations (a counting loop with constant bounds)";
    result.reason = "the loop runs at most " +
                    integer2string(*constant_trip_count) + " times";
  }
  else
  {
    const auto bound = loop_bound_size(context, loop);
    if(bound.has_value() && bound->category != perf_size_categoryt::UNKNOWN)
      result = *bound;
    else
    {
      result = exit_size(context, loop);
      if(result.category == perf_size_categoryt::UNKNOWN && bound.has_value())
        result.reason = bound->reason + "; " + result.reason;
    }
  }
  trip_counts.emplace(key, result);
  return result;
}

std::optional<mp_integer> perf_gatingt::fixed_object_size(
  const function_contextt &context,
  goto_programt::const_targett t,
  const exprt &pointer) const
{
  if(const auto literal = perf_string_literal(pointer))
    return mp_integer{literal->size() + 1};
  // `&a[i]` or `a` (decayed) for an array a of constant size, also as a
  // member of a struct.
  const exprt &p = skip_typecast(pointer);
  if(p.id() == ID_address_of)
  {
    const exprt &object = to_address_of_expr(p).object();
    const exprt &array =
      object.id() == ID_index ? to_index_expr(object).array() : object;
    if(array.type().id() == ID_array)
    {
      const auto size = pointer_offset_size(array.type(), context.ns);
      if(size.has_value())
        return size->get();
    }
  }
  const pointer_targetst target = context.targets(t, pointer);
  if(
    target.unknown || target.heap || target.foreign ||
    !target.parameters.empty() || !target.global_pointers.empty() ||
    target.objects.empty())
  {
    return {};
  }
  mp_integer result = 0;
  for(const auto &object : target.objects)
  {
    const typet &type = context.ns.lookup(object).type;
    if(type.id() != ID_array)
      return {};
    const auto size = pointer_offset_size(type, context.ns);
    if(!size.has_value())
      return {};
    result = std::max(result, size->get());
  }
  return result;
}

std::optional<mp_integer> perf_gatingt::literal_arguments(
  const irep_idt &function,
  std::size_t index,
  std::size_t depth)
{
  if(!call_sites_done)
  {
    call_sites_done = true;
    const auto &functions = goto_model.goto_functions.function_map;
    for(const auto &entry : functions)
    {
      for(auto t = entry.second.body.instructions.begin();
          t != entry.second.body.instructions.end();
          ++t)
      {
        // The expressions that may take a function's address.
        std::vector<exprt> uses;
        if(t->is_function_call())
        {
          const exprt &f = t->call_function();
          if(f.id() == ID_symbol)
            call_sites[to_symbol_expr(f).identifier()].emplace_back(
              entry.first, t);
          else
            uses.push_back(f);
          for(const auto &argument : t->call_arguments())
            uses.push_back(argument);
        }
        else
          uses = perf_read_expressions(*t);
        for(const exprt &e : uses)
        {
          for(const auto &identifier : find_symbol_identifiers(e))
          {
            if(functions.count(identifier) != 0)
              address_taken.insert(identifier);
          }
        }
      }
    }
    // Static initialisers (tables of function pointers in object files).
    for(const auto &entry : goto_model.symbol_table.symbols)
    {
      if(entry.second.is_type || entry.second.type.id() == ID_code)
        continue;
      for(const auto &identifier : find_symbol_identifiers(entry.second.value))
      {
        if(functions.count(identifier) != 0)
          address_taken.insert(identifier);
      }
    }
  }
  if(address_taken.count(function) != 0)
    return {};
  const auto sites = call_sites.find(function);
  if(sites == call_sites.end() || sites->second.empty())
    return {};
  mp_integer largest = 0;
  for(const auto &site : sites->second)
  {
    const auto &arguments = site.second->call_arguments();
    if(index >= arguments.size())
      return {};
    if(const auto literal = perf_string_literal(arguments[index]))
    {
      largest = std::max(largest, mp_integer{literal->size() + 1});
      continue;
    }
    // A parameter of the caller, passed on.
    const exprt &argument = skip_typecast(arguments[index]);
    const auto caller = goto_model.goto_functions.function_map.find(site.first);
    if(
      depth == 0 || argument.id() != ID_symbol || site.first == function ||
      caller == goto_model.goto_functions.function_map.end())
    {
      return {};
    }
    const auto &parameters = caller->second.parameter_identifiers;
    const auto k = std::find(
      parameters.begin(),
      parameters.end(),
      to_symbol_expr(argument).identifier());
    if(k == parameters.end())
      return {};
    const auto passed = literal_arguments(
      site.first, static_cast<std::size_t>(k - parameters.begin()), depth - 1);
    if(!passed.has_value())
      return {};
    largest = std::max(largest, *passed);
  }
  return largest;
}

std::optional<perf_quantityt> perf_gatingt::callee_bound_size(
  const function_contextt &context,
  goto_programt::const_targett call)
{
  if(!options.loop_bounds)
    return {};
  const irep_idt callee = perf_callee_name(call->call_function());
  const auto f = goto_model.goto_functions.function_map.find(callee);
  if(
    callee.empty() || f == goto_model.goto_functions.function_map.end() ||
    !f->second.body_available() || !perf_analysed(f->second))
  {
    return {};
  }
  // The loop bounds count the callee's own iterations only: its calls must
  // have constant cost (no traversals, no calls with unknown cost).
  for(const auto &instruction : f->second.body.instructions)
  {
    if(!instruction.is_function_call())
      continue;
    const irep_idt name = perf_callee_name(instruction.call_function());
    const auto effects = perf_library_effects(name);
    if(
      name.empty() || !effects.has_value() ||
      perf_library_traversal(name) != nullptr ||
      perf_library_linear_cost_argument(name).has_value() ||
      perf_library_accumulator(name) != nullptr || effects->unknown)
    {
      return {};
    }
  }
  if(skip_bounds(callee).has_value())
    return {};
  loop_bound_analysist &analysis = bound_analysis();
  const auto start = std::chrono::steady_clock::now();
  const bool first = bounded_functions.insert(callee).second;
  if(first)
    analysis.set_max_seconds(options.bound_total_seconds - bound_seconds);
  const function_boundst &bounds = analysis.analyse(callee);
  if(first)
    record_bound_time(callee, start);
  if(!bounds.error.empty() || bounds.cost.is_infinity())
    return {};
  perf_quantityt result = classify_bound(
    callee, bounds.cost, bounds.symbols, call, context.function_id);
  result.text = "`" + id2string(callee) + "` runs " + result.text;
  if(result.category == perf_size_categoryt::SMALL)
    result.reason = "`" + id2string(callee) + "` runs " + result.reason;
  return result;
}

perf_quantityt perf_gatingt::work_size(
  const function_contextt &context,
  const loop_contextt &loop,
  const perf_findingt &finding)
{
  const perf_workt &work = finding.work;
  const goto_programt::const_targett site = *work.site;
  const std::string pointer_text = context.to_string(work.pointer);
  const std::string text = "the size of the object `" + pointer_text + "`";
  if(const auto size = fixed_object_size(context, site, work.pointer))
  {
    perf_quantityt result;
    result.text = text + " (" + integer2string(*size) + " bytes)";
    if(*size <= options.small_size)
    {
      result.category = perf_size_categoryt::SMALL;
      result.reason = "`" + pointer_text + "` points to an object of at most " +
                      integer2string(*size) + " bytes";
      return result;
    }
  }
  // A parameter that every call in the model passes a short string literal
  // (an exported helper called with " \t" or "-"): the parameter of an
  // exported function is weak evidence of a large object.
  const exprt &pointer = skip_typecast(work.pointer);
  if(pointer.id() == ID_symbol)
  {
    const auto index =
      context.parameter_index.find(to_symbol_expr(pointer).identifier());
    if(index != context.parameter_index.end())
    {
      const auto size =
        literal_arguments(context.function_id, index->second, 3);
      if(size.has_value() && *size <= options.small_size)
      {
        perf_quantityt result;
        result.category = perf_size_categoryt::SMALL;
        result.text = text;
        result.reason = "every call in the model passes `" + pointer_text +
                        "` a string literal of at most " +
                        integer2string(*size) + " bytes";
        return result;
      }
    }
  }
  if(work.length.is_not_nil())
  {
    const auto length = numeric_cast<mp_integer>(skip_typecast(work.length));
    if(length.has_value() && *length <= options.small_size)
    {
      perf_quantityt result;
      result.category = perf_size_categoryt::SMALL;
      result.text = text + " (length " + integer2string(*length) + ")";
      result.reason =
        "the traversal is limited to " + integer2string(*length) + " elements";
      return result;
    }
  }
  if(const auto callee = callee_bound_size(context, site))
  {
    if(callee->category != perf_size_categoryt::UNKNOWN)
      return *callee;
  }
  perf_provenancet provenance =
    input.evaluate_resolved(context.function_id, work.pointer);
  if(work.length.is_not_nil())
  {
    provenance.join(input.evaluate_resolved(context.function_id, work.length));
  }
  return perf_quantity_of(provenance, text);
}

/// \return true if an exit condition of \p loop reads the result of
///   \p call, so that the traversal is also the loop's bound
static bool
bounds_loop(const loop_contextt &loop, goto_programt::const_targett call)
{
  if(call->call_lhs().id() != ID_symbol)
    return false;
  const irep_idt &result = to_symbol_expr(call->call_lhs()).identifier();
  for(const auto &t : *loop.loop)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    if(exits && has_symbol_expr(t->condition(), result, false))
      return true;
  }
  return false;
}

void perf_gatingt::gate(
  const function_contextt &context,
  const loop_contextt &loop,
  const std::optional<mp_integer> &constant_trip_count,
  perf_findingt &finding)
{
  perf_size_gatet gate;
  const perf_quantityt trips = trip_count(context, loop, constant_trip_count);
  gate.trip_count = trips.text;
  gate.evidence = trips.evidence;
  auto small_or_unknown = [&gate](const perf_quantityt &q)
  {
    gate.category = q.category;
    gate.reason = q.reason;
  };

  switch(finding.work.kind)
  {
  case perf_workt::kindt::ITERATIONS:
    gate.saving = "O(n) -> O(k), k = the iterations until the result is fixed";
    gate.work = "constant per iteration";
    small_or_unknown(trips);
    break;
  case perf_workt::kindt::QUADRATIC:
    gate.saving = "O(n^2) -> O(n)";
    gate.work = "grows with the iterations";
    small_or_unknown(trips);
    if(finding.cap.has_value())
    {
      // A collection that stops growing at a limit K costs O(n*K): a large
      // saving only if K is large (requirement R2a).
      const perf_finding_capt &cap = *finding.cap;
      gate.evidence.push_back("cap: " + cap.text);
      if(cap.value.has_value() && *cap.value < options.large_cap)
      {
        const std::string value = integer2string(*cap.value);
        gate.category = perf_size_categoryt::SMALL;
        gate.reason = "the collection is capped at " + value +
                      " items, below " + std::to_string(options.large_cap) +
                      ": " + cap.text;
        gate.saving = "O(n*K) -> O(n), K = " + value;
      }
      else if(cap.value.has_value())
      {
        gate.saving =
          "O(n*min(n,K)) -> O(n), K = " + integer2string(*cap.value);
      }
    }
    break;
  case perf_workt::kindt::SEARCH:
    gate.saving = "O(n*m) -> O(n+m)";
    gate.work = "linear in the collection searched";
    small_or_unknown(trips);
    break;
  case perf_workt::kindt::SYSTEM_CALLS:
    gate.saving = "n system calls -> n/B, B = the items per buffer";
    gate.work = "one system call";
    small_or_unknown(trips);
    break;
  case perf_workt::kindt::RETAINED_COPIES:
    gate.saving = "peak memory O(n^2) -> O(n)";
    gate.work = "a kept copy whose size grows with the iterations";
    small_or_unknown(trips);
    break;
  case perf_workt::kindt::MEMORY:
    gate.saving = "n items x the bytes per item in the cost";
    gate.work = "one item stored";
    small_or_unknown(trips);
    break;
  case perf_workt::kindt::TRAVERSAL:
  {
    const perf_quantityt work = work_size(context, loop, finding);
    gate.work = work.text;
    gate.evidence.insert(
      gate.evidence.end(), work.evidence.begin(), work.evidence.end());
    if(bounds_loop(loop, *finding.work.site))
    {
      // `for(i = 0; i < strlen(s); i++)`: the traversal bounds the loop.
      gate.saving = "O(m^2) -> O(m)";
      gate.trip_count = "bounded by the traversal itself (m)";
      small_or_unknown(work);
    }
    else
    {
      gate.saving = "O(n*m) -> O(n+m)";
      if(trips.category == perf_size_categoryt::SMALL)
        small_or_unknown(trips);
      else if(work.category == perf_size_categoryt::SMALL)
        small_or_unknown(work);
      else if(
        trips.category == perf_size_categoryt::LARGE &&
        work.category == perf_size_categoryt::LARGE)
      {
        gate.category = perf_size_categoryt::LARGE;
      }
      else
      {
        gate.category = perf_size_categoryt::UNKNOWN;
        std::vector<std::string> reasons;
        if(trips.category == perf_size_categoryt::UNKNOWN)
          reasons.push_back("trip count: " + trips.reason);
        if(work.category == perf_size_categoryt::UNKNOWN)
          reasons.push_back("work per iteration: " + work.reason);
        gate.reason = join_text(reasons);
      }
    }
    break;
  }
  }
  if(gate.category == perf_size_categoryt::LARGE && finding.not_large)
  {
    gate.category = perf_size_categoryt::UNKNOWN;
    gate.reason = *finding.not_large;
  }
  if(gate.category == perf_size_categoryt::LARGE)
    gate.reason.clear();
  finding.size = std::move(gate);
}
