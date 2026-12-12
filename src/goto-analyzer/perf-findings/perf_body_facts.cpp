/*******************************************************************\

Module: Performance findings: facts about function bodies

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: facts about function bodies

#include "perf_body_facts.h"

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <analyses/natural_loops.h>

#include "perf_function_context.h"
#include "perf_rust.h"
#include "perf_tail.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <limits>
#include <tuple>
#include <unordered_map>

/// Collect into \p terms what integer expression \p expr depends on; if
/// \p growing, only the terms that \p expr grows with: not subtrahends, not
/// operands of `%`, `&`, `>>` or of a conditional (a minimum).
static void depends(
  const function_contextt &context,
  const exprt &expr,
  perf_value_termst &terms,
  std::set<irep_idt> &visited,
  std::size_t depth,
  bool growing = false)
{
  const exprt &e = skip_typecast(expr);
  if(e.is_constant() || e.id() == ID_sizeof)
    return;
  if(growing)
  {
    if(e.id() == ID_minus && e.operands().size() == 2)
    {
      depends(
        context, to_minus_expr(e).op0(), terms, visited, depth + 1, growing);
      return;
    }
    if(
      e.id() == ID_mod || e.id() == ID_bitand || e.id() == ID_shr ||
      e.id() == ID_lshr || e.id() == ID_ashr || e.id() == ID_if ||
      e.id() == ID_unary_minus)
    {
      return;
    }
  }
  if(depth > 6)
  {
    terms.other = true;
    return;
  }
  if(e.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(e).identifier();
    const auto parameter = context.parameter_index.find(identifier);
    const auto definitions = context.definitions.find(identifier);
    if(
      parameter != context.parameter_index.end() &&
      definitions == context.definitions.end())
    {
      terms.parameters.insert(parameter->second);
      return;
    }
    if(
      context.is_global(identifier) ||
      definitions == context.definitions.end() ||
      definitions->second.size() > 4 || context.is_dirty(identifier))
    {
      terms.other = true;
      return;
    }
    if(!visited.insert(identifier).second)
      return;
    for(const auto &definition : definitions->second)
    {
      if(definition->is_assign())
      {
        depends(
          context,
          definition->assign_rhs(),
          terms,
          visited,
          depth + 1,
          growing);
        continue;
      }
      // The result of a call that is only passed integers (e.g. an
      // overflow-checking multiplication), or that writes nothing, is taken
      // to depend on its arguments.
      bool values_only = true;
      for(const auto &argument : definition->call_arguments())
        values_only &= argument.type().id() != ID_pointer;
      if(!values_only && !context.call_effects(definition).writes_nothing())
      {
        terms.other = true;
        continue;
      }
      for(const auto &argument : definition->call_arguments())
      {
        if(argument.type().id() != ID_pointer)
          depends(context, argument, terms, visited, depth + 1, growing);
      }
    }
    return;
  }
  if(e.id() == ID_member || e.id() == ID_dereference || e.id() == ID_index)
  {
    if(const auto path = context.lvalue_path(e))
      terms.paths.insert(*path);
    else
      terms.other = true;
    return;
  }
  if(e.id() == ID_side_effect || e.id() == ID_nondet_symbol)
  {
    terms.other = true;
    return;
  }
  for(const auto &op : e.operands())
    depends(context, op, terms, visited, depth + 1, growing);
}

static perf_value_termst
depends(const function_contextt &context, const exprt &e, bool growing = false)
{
  perf_value_termst terms;
  std::set<irep_idt> visited;
  depends(context, e, terms, visited, 0, growing);
  return terms;
}

/// \return \p expr with local variables that have a single definition
///   replaced by their definition (to a limited depth)
static exprt expand(const function_contextt &context, exprt expr, int depth)
{
  if(depth > 4)
    return expr;
  if(expr.id() == ID_symbol)
  {
    if(
      const auto definition =
        context.single_definition(to_symbol_expr(expr).identifier()))
    {
      return expand(context, (*definition)->assign_rhs(), depth + 1);
    }
    return expr;
  }
  for(auto &op : expr.operands())
    op = expand(context, op, depth + 1);
  return expr;
}

/// \return true if \p expr reads the location \p path, possibly through a
///   chain of at most \p depth local copies (copies may form a cycle, as in
///   `if(c) a = b; else b = a;`)
static bool reads_path(
  const function_contextt &context,
  const exprt &expr,
  const perf_patht &path,
  std::size_t depth = 8)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_symbol)
  {
    const auto definition =
      context.single_definition(to_symbol_expr(e).identifier());
    return depth > 0 && definition.has_value() &&
           reads_path(context, (*definition)->assign_rhs(), path, depth - 1);
  }
  const auto read = context.lvalue_path(e);
  return read.has_value() && *read == path;
}

/// \return true if \p expr reads the location \p path anywhere
static bool reads_path_anywhere(
  const function_contextt &context,
  const exprt &expr,
  const perf_patht &path)
{
  if(reads_path(context, expr, path))
    return true;
  for(const auto &op : expr.operands())
  {
    if(reads_path_anywhere(context, op, path))
      return true;
  }
  return false;
}

/// The results of scaled_through_locals for one location, by the local and
/// the depth at which the search reaches it
using scaled_cachet = std::map<std::pair<irep_idt, int>, bool>;

static bool scaled_through_locals(
  const function_contextt &context,
  const exprt &expr,
  const perf_patht &path,
  int depth,
  scaled_cachet &cache);

/// \return true if the call \p d computes a geometrically grown value of
///   \p path with a std function of perf_rust_valuet: a product with a
///   constant of at least 2 (`(cap as usize).checked_mul(2)`), a sum of a
///   value with itself, a left shift, the next power of two, or a value
///   passed through an unwrapping, a conversion, a minimum or a maximum of
///   such a value (`u32::try_from(x.max(min_cap)).expect(..)`)
static bool scaled_by_value_function(
  const function_contextt &context,
  const goto_programt::instructiont &d,
  const perf_patht &path,
  int depth,
  scaled_cachet &cache)
{
  const auto kind =
    perf_rust_value_function(perf_callee_name(d.call_function()), context.ns);
  if(!kind.has_value())
    return false;
  const auto &arguments = d.call_arguments();
  auto constant_at_least = [](const exprt &e, int minimum)
  {
    const auto value = numeric_cast<mp_integer>(skip_typecast(e));
    return value.has_value() && *value >= minimum;
  };
  switch(*kind)
  {
  case perf_rust_valuet::PASS:
    for(const auto &argument : arguments)
    {
      if(
        argument.type().id() != ID_pointer &&
        (scaled_through_locals(context, argument, path, depth + 1, cache) ||
         (perf_scales_variable(expand(context, argument, 0)) &&
          reads_path_anywhere(context, argument, path))))
      {
        return true;
      }
    }
    return false;
  case perf_rust_valuet::MULTIPLY:
  case perf_rust_valuet::SHIFT_LEFT:
    if(arguments.size() != 2)
      return false;
    for(std::size_t i = 0; i < 2; ++i)
    {
      if(
        constant_at_least(
          arguments[1 - i], *kind == perf_rust_valuet::MULTIPLY ? 2 : 1) &&
        reads_path_anywhere(context, arguments[i], path))
      {
        return true;
      }
    }
    return false;
  case perf_rust_valuet::ADD:
    return arguments.size() == 2 &&
           reads_path_anywhere(context, arguments[0], path) &&
           skip_typecast(expand(context, arguments[0], 0)) ==
             skip_typecast(expand(context, arguments[1], 0));
  case perf_rust_valuet::POWER_OF_TWO:
    return arguments.size() == 1 &&
           reads_path_anywhere(context, arguments[0], path);
  }
  return false;
}

/// \return true if the definition \p d of a local, which the search of
///   scaled_through_locals reaches at \p depth, is a geometrically grown
///   value of \p path, possibly through further locals
static bool scaled_definition(
  const function_contextt &context,
  const goto_programt::instructiont &d,
  const perf_patht &path,
  int depth,
  scaled_cachet &cache)
{
  if(d.is_assign())
  {
    // Copies (Rust moves between the calls of a chain) to the full
    // depth, other assignments to a depth of 3.
    if(depth > 3 && skip_typecast(d.assign_rhs()).id() != ID_symbol)
      return false;
    return (perf_scales_variable(expand(context, d.assign_rhs(), 0)) &&
            reads_path_anywhere(context, d.assign_rhs(), path)) ||
           scaled_through_locals(
             context, d.assign_rhs(), path, depth + 1, cache);
  }
  if(!d.is_function_call())
    return false;
  if(scaled_by_value_function(context, d, path, depth, cache))
    return true;
  const function_summaryt *callee =
    context.body_summary(perf_callee_name(d.call_function()));
  return callee != nullptr && callee->returns_scaled.has_value() &&
         *callee->returns_scaled < d.call_arguments().size() &&
         reads_path_anywhere(
           context, d.call_arguments()[*callee->returns_scaled], path);
}

/// \return true if \p expr is a local variable one of whose definitions
///   (looking through copies) is a geometrically grown value of \p path:
///   `n = cap ? cap * 2 : 16; if(n > max) n = max; cap = n;`, the result
///   of a function that grows a capacity, `n = xmlGrowCapacity(cap, ...)`,
///   or computed by Rust's checked arithmetic and conversions
///   (scaled_by_value_function).
///   The result for a local depends only on the depth at which the search
///   reaches it (and on \p path), so \p cache keeps it: without it, the
///   search visits every chain of copies up to the depth limit, which is
///   exponential in that limit when locals are copied into each other in
///   many places (as in a dynamic programming loop).
static bool scaled_through_locals(
  const function_contextt &context,
  const exprt &expr,
  const perf_patht &path,
  int depth,
  scaled_cachet &cache)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_symbol || depth > 8)
    return false;
  const auto definitions =
    context.definitions.find(to_symbol_expr(e).identifier());
  if(definitions == context.definitions.end())
    return false;
  const std::pair<irep_idt, int> key{definitions->first, depth};
  const auto cached = cache.find(key);
  if(cached != cache.end())
    return cached->second;
  const bool result = std::any_of(
    definitions->second.begin(),
    definitions->second.end(),
    [&](goto_programt::const_targett d)
    { return scaled_definition(context, *d, path, depth, cache); });
  cache.emplace(key, result);
  return result;
}

/// Record in \p facts how the assignment \p t changes an integer field:
/// it increases it (`P = P + e` with `e` positive or unsigned), decreases
/// it (`P = P - e`), or resets it (any other value; the old value wrapped by
/// `%` or `&` counts as a reset).
static void find_growth(
  const function_contextt &context,
  goto_programt::const_targett t,
  perf_body_factst &facts)
{
  const exprt &lhs = t->assign_lhs();
  if(lhs.type().id() != ID_signedbv && lhs.type().id() != ID_unsignedbv)
    return;
  const auto path = context.lvalue_path(lhs);
  if(!path.has_value())
    return;
  if(perf_scales_variable(expand(context, t->assign_rhs(), 0)))
    facts.scaled_fields.insert(*path);
  // Through a local with several definitions (`n = cap ? cap * 2 : 16;
  // if(n > max) n = max; cap = n;`), or the result of a function that grows
  // a capacity (`n = xmlGrowCapacity(cap, ...); cap = n;`).
  scaled_cachet cache;
  if(scaled_through_locals(context, t->assign_rhs(), *path, 0, cache))
    facts.scaled_fields.insert(*path);
  if(facts.once.count(t->location_number) != 0)
    return;
  // Locals with a single definition are replaced by it, so that
  // `n = P + k; P = n;` is seen as growth.
  const exprt expanded = expand(context, t->assign_rhs(), 0);
  const exprt &rhs = skip_typecast(expanded);
  if(rhs.id() == ID_plus && rhs.operands().size() == 2)
  {
    for(std::size_t i = 0; i < 2; ++i)
    {
      const exprt &self = rhs.operands()[i];
      const exprt &amount = skip_typecast(rhs.operands()[1 - i]);
      if(!reads_path(context, self, *path))
        continue;
      const auto value = numeric_cast<mp_integer>(amount);
      if(
        (value.has_value() && *value >= 1) ||
        (!value.has_value() && amount.type().id() == ID_unsignedbv))
      {
        facts.grown_fields[*path] = context.to_string(amount);
        facts.growth_sites[*path].insert(t->location_number);
        return;
      }
      if(value.has_value() && *value <= -1)
      {
        facts.shrunk_fields.insert(*path);
        facts.undo_sites[*path].insert(t->location_number);
        return;
      }
      // An increment of unknown sign: neither growth nor a reset.
      return;
    }
  }
  if(
    rhs.id() == ID_minus && rhs.operands().size() == 2 &&
    reads_path(context, to_minus_expr(rhs).op0(), *path))
  {
    facts.shrunk_fields.insert(*path);
    facts.undo_sites[*path].insert(t->location_number);
    return;
  }
  // `P = P` (a copy through a local) changes nothing; any other value that
  // is not computed by adding to the old one is a reset.
  if(reads_path(context, rhs, *path))
    return;
  if(
    rhs.id() != ID_mod && rhs.id() != ID_bitand &&
    reads_path_anywhere(context, rhs, *path) && !perf_scales_variable(rhs))
  {
    // Computed from the old value in another way (e.g. `P = max(P, n)`):
    // neither growth nor a reset.
    return;
  }
  facts.reset_fields.insert(*path);
  facts.undo_sites[*path].insert(t->location_number);
  if(rhs.is_constant())
    facts.empty_sites[*path].insert(t->location_number);
}

/// \return true if \p expr is a constant of at least 16 (a capacity, not a
///   flag or emptiness test)
static bool capacity_constant(const exprt &expr)
{
  const auto value = numeric_cast<mp_integer>(skip_typecast(expr));
  return value.has_value() && *value >= 16;
}

/// Record in \p facts the integer fields that the condition of goto \p t
/// compares with a constant capacity: `P < K`, `P + n > K` and the like,
/// with one side a constant of at least 16 and the other reading P.
static void find_bounds(
  const function_contextt &context,
  goto_programt::const_targett t,
  perf_body_factst &facts)
{
  exprt condition = skip_typecast(t->condition());
  if(condition.id() == ID_not)
    condition = skip_typecast(to_not_expr(condition).op());
  if(
    condition.id() != ID_lt && condition.id() != ID_le &&
    condition.id() != ID_gt && condition.id() != ID_ge)
  {
    return;
  }
  const exprt &lhs = to_binary_expr(condition).lhs();
  const exprt &rhs = to_binary_expr(condition).rhs();
  const exprt *other = capacity_constant(rhs)   ? &lhs
                       : capacity_constant(lhs) ? &rhs
                                                : nullptr;
  if(other == nullptr)
    return;
  const mp_integer value =
    *numeric_cast<mp_integer>(skip_typecast(other == &lhs ? rhs : lhs));
  // Through at most a few local definitions (which may form cycles).
  std::size_t steps = 0;
  std::function<void(const exprt &)> collect = [&](const exprt &e)
  {
    if(++steps > 16)
      return;
    const exprt &x = skip_typecast(e);
    if(
      (x.id() == ID_member || x.id() == ID_dereference) &&
      (x.type().id() == ID_signedbv || x.type().id() == ID_unsignedbv))
    {
      if(const auto path = context.lvalue_path(x))
      {
        facts.bounded_fields.insert(*path);
        const auto entry = facts.bounded_values.emplace(*path, value);
        if(!entry.second && value < entry.first->second)
          entry.first->second = value;
      }
      return;
    }
    if(x.id() == ID_symbol)
    {
      const auto definition =
        context.single_definition(to_symbol_expr(x).identifier());
      if(definition.has_value())
        collect((*definition)->assign_rhs());
      return;
    }
    if(x.id() == ID_plus)
    {
      for(const auto &op : x.operands())
        collect(op);
    }
  };
  collect(*other);
}

/// A tested value that tells whether a flag is set: the flag (by its key)
/// and whether the value is non-zero when the flag is unset (the result of
/// Rust's `Option::is_none`).
using perf_flag_testt = std::optional<std::pair<std::string, bool>>;

/// Record in \p implied the flags (by test_key) whose value \p condition
/// fixes when it has the value \p polarity: true if the flag is set.
static void implied_flags(
  const exprt &condition,
  bool polarity,
  const std::function<perf_flag_testt(const exprt &)> &test_key,
  std::map<std::string, bool> &implied)
{
  const exprt &c = skip_typecast(condition);
  if(c.id() == ID_not)
  {
    implied_flags(to_not_expr(c).op(), !polarity, test_key, implied);
    return;
  }
  if((c.id() == ID_and && polarity) || (c.id() == ID_or && !polarity))
  {
    for(const auto &op : c.operands())
      implied_flags(op, polarity, test_key, implied);
    return;
  }
  if(
    (c.id() == ID_notequal || c.id() == ID_equal) &&
    skip_typecast(to_binary_expr(c).rhs()).is_zero())
  {
    if(const auto key = test_key(to_binary_expr(c).lhs()))
    {
      implied.emplace(
        key->first, ((c.id() == ID_notequal) == polarity) != key->second);
    }
    return;
  }
  if(c.type().id() == ID_bool && c.id() != ID_symbol)
    return;
  if(const auto key = test_key(c))
    implied.emplace(key->first, polarity != key->second);
}

/// \return the object that \p pointer points to, if it is the address of
///   an object, also through local copies (`p = &self.cache; ...(p)`)
static std::optional<exprt>
pointee_object(const function_contextt &context, const exprt &pointer)
{
  exprt p = skip_typecast(pointer);
  for(std::size_t depth = 0; depth < 4; ++depth)
  {
    if(p.id() == ID_address_of)
      return to_address_of_expr(p).object();
    if(p.id() != ID_symbol)
      return {};
    const auto definition =
      context.single_definition(to_symbol_expr(p).identifier());
    if(!definition.has_value())
      return {};
    p = skip_typecast((*definition)->assign_rhs());
  }
  return {};
}

/// \return true if \p value, a value of a Rust `Option` type, is built as
///   `Some(..)`: a local (also through copies) whose `Some` variant the
///   function assigns (`t.Some = {b}`, or `t.cases.Some` for a tagged
///   layout), the lowering of `x = Some(b)`
static bool built_as_some(const function_contextt &context, const exprt &value)
{
  exprt v = skip_typecast(value);
  for(std::size_t depth = 0; depth < 4 && v.id() == ID_symbol; ++depth)
  {
    const irep_idt &identifier = to_symbol_expr(v).identifier();
    auto is_local = [&identifier](const exprt &e) {
      return e.id() == ID_symbol &&
             to_symbol_expr(e).identifier() == identifier;
    };
    forall_goto_program_instructions(t, context.goto_function.body)
    {
      if(!t->is_assign() || t->assign_lhs().id() != ID_member)
        continue;
      const member_exprt &member = to_member_expr(t->assign_lhs());
      if(member.get_component_name() != "Some")
        continue;
      const exprt &compound = member.compound();
      if(
        is_local(compound) || (compound.id() == ID_member &&
                               is_local(to_member_expr(compound).compound())))
      {
        return true;
      }
    }
    // a copy of another local (`v = tmp; x = v`)
    const auto definition = context.single_definition(identifier);
    if(!definition.has_value())
      return false;
    v = skip_typecast((*definition)->assign_rhs());
  }
  return false;
}

std::set<unsigned> perf_once_region(
  const function_contextt &context,
  bool local_flags,
  const natural_loopst::loopt *within)
{
  const goto_programt &body = context.goto_function.body;
  // The flags: lvalues assigned a non-zero constant, by their text.
  std::map<std::string, std::vector<goto_programt::const_targett>> flags;
  auto flag_key =
    [&context, local_flags](const exprt &lvalue) -> std::optional<std::string>
  {
    const exprt &e = skip_typecast(lvalue);
    if(e.id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(e).identifier();
      if(context.is_global(identifier) || local_flags)
        return id2string(identifier);
      return {};
    }
    if(e.id() != ID_member)
      return {};
    if(const auto path = context.lvalue_path(e))
      return path->to_string();
    return {};
  };
  forall_goto_program_instructions(t, body)
  {
    if(!t->is_assign())
      continue;
    // A Rust `Option` set to `Some(..)` (`self.cache = Some(b)`) is a flag
    // that is set; `is_none()` tests it.
    if(
      perf_rust_option_type(t->assign_lhs().type(), context.ns) &&
      built_as_some(context, t->assign_rhs()))
    {
      if(const auto key = flag_key(t->assign_lhs()))
        flags[*key].push_back(t);
      continue;
    }
    const auto value = numeric_cast<mp_integer>(skip_typecast(t->assign_rhs()));
    if(!value.has_value() || *value == 0)
      continue;
    if(const auto key = flag_key(t->assign_lhs()))
      flags[*key].push_back(t);
  }
  std::set<unsigned> result;
  if(flags.empty())
    return result;
  // The tested values: the flags themselves, and the results of
  // `Option::is_none(&F)` (non-zero when F is unset) and `is_some(&F)`.
  auto test_key = [&context, &flag_key](const exprt &value) -> perf_flag_testt
  {
    if(const auto key = flag_key(value))
      return std::make_pair(*key, false);
    const exprt &e = skip_typecast(value);
    if(e.id() != ID_symbol)
      return {};
    const auto definitions =
      context.definitions.find(to_symbol_expr(e).identifier());
    if(
      definitions == context.definitions.end() ||
      definitions->second.size() != 1 ||
      !definitions->second.front()->is_function_call() ||
      definitions->second.front()->call_arguments().size() != 1)
    {
      return {};
    }
    const auto &call = *definitions->second.front();
    const auto none =
      perf_rust_option_test(perf_callee_name(call.call_function()), context.ns);
    if(!none.has_value())
      return {};
    const auto object = pointee_object(context, call.call_arguments().front());
    if(!object.has_value())
      return {};
    if(const auto key = flag_key(*object))
      return std::make_pair(*key, *none);
    return {};
  };
  std::map<unsigned, std::vector<unsigned>> all_predecessors;
  // Reachability from the entry, without one edge.
  auto reachable = [&body](
                     goto_programt::const_targett from,
                     goto_programt::const_targett cut_from,
                     goto_programt::const_targett cut_to)
  {
    std::set<unsigned> seen{from->location_number};
    std::vector<goto_programt::const_targett> work{from};
    while(!work.empty())
    {
      const auto t = work.back();
      work.pop_back();
      for(const auto &s : body.get_successors(t))
      {
        if(t == cut_from && s == cut_to)
          continue;
        if(seen.insert(s->location_number).second)
          work.push_back(s);
      }
    }
    return seen;
  };
  forall_goto_program_instructions(t, body)
  {
    if(
      !t->is_goto() || !t->has_condition() || t->targets.size() != 1 ||
      (within != nullptr && !within->contains(t)))
    {
      continue;
    }
    // The flags that the branch tests: on each edge, the flags it requires
    // to be unset (`F`, `F != 0`, `F == 0`, `!F`, also in conjunctions).
    const auto next = std::next(t);
    if(next == body.instructions.end())
      continue;
    for(const bool jump : {true, false})
    {
      std::map<std::string, bool> implied;
      implied_flags(t->condition(), jump, test_key, implied);
      const goto_programt::const_targett unset = jump ? t->get_target() : next;
      for(const auto &flag : implied)
      {
        const auto set = flags.find(flag.first);
        if(flag.second || set == flags.end())
          continue;
        const std::set<unsigned> outside =
          reachable(body.instructions.begin(), t, unset);
        const std::set<unsigned> guarded = reachable(unset, t, unset);
        std::set<unsigned> region;
        for(const auto n : guarded)
        {
          if(outside.count(n) == 0)
            region.insert(n);
        }
        // Only the instructions of the region that can still reach an
        // assignment of the flag run once: an error path that sets the flag
        // and returns does not make the rest of the region one-time.
        std::vector<unsigned> work;
        for(const auto &assignment : set->second)
        {
          if(region.count(assignment->location_number) != 0)
            work.push_back(assignment->location_number);
        }
        if(work.empty())
          continue;
        std::map<unsigned, std::vector<unsigned>> predecessors;
        forall_goto_program_instructions(n, body)
        {
          if(region.count(n->location_number) == 0)
            continue;
          for(const auto &s : body.get_successors(n))
          {
            if(region.count(s->location_number) != 0)
              predecessors[s->location_number].push_back(n->location_number);
          }
        }
        std::set<unsigned> reaches{work.begin(), work.end()};
        while(!work.empty())
        {
          const unsigned n = work.back();
          work.pop_back();
          for(const auto p : predecessors[n])
          {
            if(reaches.insert(p).second)
              work.push_back(p);
          }
        }
        // Not the instructions from which the test can be reached again
        // without an assignment of the flag: a retry until done
        // (`if(!done) { if(read(..) == EOF) done = true; }`) repeats them.
        if(all_predecessors.empty())
        {
          forall_goto_program_instructions(n, body)
          {
            for(const auto &s : body.get_successors(n))
              all_predecessors[s->location_number].push_back(
                n->location_number);
          }
        }
        std::set<unsigned> setters;
        for(const auto &assignment : set->second)
          setters.insert(assignment->location_number);
        std::set<unsigned> again{t->location_number};
        std::vector<unsigned> back{t->location_number};
        while(!back.empty())
        {
          const unsigned n = back.back();
          back.pop_back();
          for(const auto p : all_predecessors[n])
          {
            if(setters.count(p) == 0 && again.insert(p).second)
              back.push_back(p);
          }
        }
        for(const auto n : reaches)
        {
          if(again.count(n) == 0)
            result.insert(n);
        }
      }
    }
  }
  return result;
}

/// \return the fields read in \p expr, and whether it dereferences a
///   pointer to a type other than a struct or union
static void collect_reads(
  const function_contextt &context,
  const exprt &expr,
  std::set<perf_fieldt> &fields,
  bool &untyped)
{
  if(expr.id() == ID_member)
  {
    if(const auto field = perf_member_field(expr, context.ns))
      fields.insert(*field);
  }
  else if(expr.id() == ID_dereference)
  {
    const typet &type = expr.type();
    if(type.id() != ID_struct_tag && type.id() != ID_union_tag)
      untyped = true;
  }
  else if(expr.id() == ID_address_of)
  {
    // Only the address is computed: the operands of index expressions are
    // read, the object is not.
    collect_reads(context, to_address_of_expr(expr).object(), fields, untyped);
    return;
  }
  for(const auto &op : expr.operands())
    collect_reads(context, op, fields, untyped);
}

/// Fill in the read set of a traversal by \p loop: the fields read in the
/// loop and on the path, and whether it reads untyped memory.
static void loop_reads(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  perf_traversed_argumentt &argument)
{
  bool untyped = false;
  for(const auto &t : loop)
  {
    for(const auto &read : perf_read_expressions(*t))
      collect_reads(context, read, argument.read_fields, untyped);
    if(t->is_function_call())
    {
      const irep_idt callee = perf_callee_name(t->call_function());
      if(!context.call_effects(t).writes_nothing())
        untyped = true;
      if(const auto *traversal = context.call_traversal(callee))
      {
        for(const auto &a : traversal->arguments)
        {
          argument.read_fields.insert(
            a.read_fields.begin(), a.read_fields.end());
          untyped |= a.reads_untyped;
        }
      }
    }
  }
  for(const auto &step : argument.path)
  {
    if(!step.field.tag.empty())
      argument.read_fields.insert(step.field);
  }
  argument.reads_untyped = untyped;
  if(argument.read_fields.size() > perf_effectst::max_written_fields)
    argument.read_fields = {perf_fieldt::any()};
}

/// \return the loops of \p body that iterate (excluding `do { } while(0)`)
static std::vector<const natural_loopst::loop_mapt::value_type *>
iterating_loops(const natural_loopst &loops, const namespacet &ns)
{
  std::vector<const natural_loopst::loop_mapt::value_type *> result;
  for(const auto &entry : loops.loop_map)
  {
    for(const auto &t : entry.second)
    {
      if(
        t->is_goto() && t->get_target() == entry.first &&
        !simplify_expr(t->condition(), ns).is_false())
      {
        result.push_back(&entry);
        break;
      }
    }
  }
  return result;
}

/// A list walk of a loop.
struct list_walkt
{
  /// The cursor: the current node, or (for a holder walk) the location
  /// that holds the pointer to it.
  symbol_exprt cursor;
  /// The link member followed.
  perf_fieldt link;
  /// True if the cursor walks the holders of the links: `ph = &(*ph)->f`.
  bool holder = false;
};

/// \return the link that call \p t follows if it is an accessor, called on
///   \p q, that returns the pointer stored at member `f` of its argument's
///   object (`next(q)` returning `q->f`)
static std::optional<perf_fieldt> accessor_link(
  const function_contextt &context,
  goto_programt::const_targett t,
  const exprt &q)
{
  const function_summaryt *summary =
    context.body_summary(perf_callee_name(t->call_function()));
  if(summary == nullptr || !summary->returns_load.has_value())
    return {};
  const perf_patht &load = *summary->returns_load;
  if(
    load.steps.size() != 1 || load.steps.front().dereference ||
    load.steps.front().field.tag.empty() ||
    load.parameter >= t->call_arguments().size() ||
    skip_typecast(t->call_arguments()[load.parameter]) != skip_typecast(q))
  {
    return {};
  }
  return load.steps.front().field;
}

/// \return the link that the assignment or call \p t, in a loop, follows
///   when it computes the next value of cursor \p q: `q->f` or `next(q)`
static std::optional<perf_fieldt> next_link(
  const function_contextt &context,
  goto_programt::const_targett t,
  const symbol_exprt &q)
{
  if(t->is_function_call())
    return accessor_link(context, t, q);
  if(!t->is_assign())
    return {};
  const exprt &rhs = skip_typecast(t->assign_rhs());
  if(
    rhs.id() != ID_member ||
    to_member_expr(rhs).struct_op().id() != ID_dereference ||
    skip_typecast(
      to_dereference_expr(to_member_expr(rhs).struct_op()).pointer()) != q)
  {
    return {};
  }
  return perf_member_field(rhs, context.ns);
}

/// \return true if every definition in \p loop of the local \p n loads
///   the pointer that \p ph points to (`n = *ph`), and there is one
static bool loads_holder(
  const natural_loopst::loopt &loop,
  const function_contextt &context,
  const exprt &n,
  const symbol_exprt &ph)
{
  if(n.id() != ID_symbol)
    return false;
  const auto definitions =
    context.definitions.find(to_symbol_expr(n).identifier());
  if(definitions == context.definitions.end())
    return false;
  bool found = false;
  for(const auto &d : definitions->second)
  {
    if(!loop.contains(d))
      continue;
    if(!d->is_assign())
      return false;
    const exprt &rhs = skip_typecast(d->assign_rhs());
    if(
      rhs.id() != ID_dereference ||
      skip_typecast(to_dereference_expr(rhs).pointer()) != ph)
    {
      return false;
    }
    found = true;
  }
  return found;
}

/// \return the list walks in \p loop: `q = q->f`, `q = next(q)` with an
///   accessor `next`, the same through a local (`e = next(q); ... q = e`),
///   and walks over the holders of the links, `ph = &(*ph)->f`, also through
///   a local (`n = *ph; ... ph = &n->f`)
static std::vector<list_walkt>
list_walks(const function_contextt &context, const natural_loopst::loopt &loop)
{
  std::vector<list_walkt> result;
  for(const auto &t : loop)
  {
    const exprt lhs = t->is_assign()          ? t->assign_lhs()
                      : t->is_function_call() ? t->call_lhs()
                                              : exprt{};
    if(lhs.id() != ID_symbol || lhs.type().id() != ID_pointer)
      continue;
    const symbol_exprt &q = to_symbol_expr(lhs);
    if(const auto link = next_link(context, t, q))
    {
      result.push_back(list_walkt{q, *link, false});
      continue;
    }
    if(!t->is_assign())
      continue;
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(rhs.id() == ID_address_of)
    {
      // ph = &(*ph)->f
      const exprt &object = to_address_of_expr(rhs).object();
      if(
        object.id() == ID_member &&
        to_member_expr(object).struct_op().id() == ID_dereference)
      {
        const exprt &node = skip_typecast(
          to_dereference_expr(to_member_expr(object).struct_op()).pointer());
        if(
          (node.id() == ID_dereference &&
           skip_typecast(to_dereference_expr(node).pointer()) == q) ||
          loads_holder(loop, context, node, q))
        {
          if(const auto link = perf_member_field(object, context.ns))
            result.push_back(list_walkt{q, *link, true});
        }
      }
      continue;
    }
    if(rhs.id() != ID_symbol)
      continue;
    // q = e, where the loop computes e only as the successor of q.
    const auto definitions =
      context.definitions.find(to_symbol_expr(rhs).identifier());
    if(definitions == context.definitions.end())
      continue;
    std::optional<perf_fieldt> link;
    bool all = true;
    for(const auto &d : definitions->second)
    {
      if(!loop.contains(d))
        continue;
      const auto l = next_link(context, d, q);
      if(!l.has_value() || (link.has_value() && !(*link == *l)))
        all = false;
      link = l;
    }
    if(all && link.has_value())
      result.push_back(list_walkt{q, *link, false});
  }
  // A cursor that follows two different links is a descent in a tree (a
  // binary search tree, a splay tree), whose cost is its depth; so is one
  // that follows a child link of a binary tree (`left`, `pRight`), as in
  // finding the minimum of a red-black tree.
  std::map<irep_idt, std::set<perf_fieldt>> links;
  for(const auto &walk : result)
    links[walk.cursor.identifier()].insert(walk.link);
  auto tree_link = [](const perf_fieldt &link)
  {
    std::string name = id2string(link.member);
    std::transform(name.begin(), name.end(), name.begin(), ::tolower);
    return name.find("left") != std::string::npos ||
           name.find("right") != std::string::npos;
  };
  result.erase(
    std::remove_if(
      result.begin(),
      result.end(),
      [&links, &tree_link](const list_walkt &walk) {
        return links[walk.cursor.identifier()].size() > 1 ||
               tree_link(walk.link);
      }),
    result.end());
  return result;
}

/// \return the object that cursor \p q of \p loop starts at: the path of
///   the value of its only assignment outside the loop (or, for a holder
///   walk, of the object that the holder it starts at points to), and the
///   bucket array, if it starts at an element of an array of lists
static std::optional<perf_patht> walk_start(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  const symbol_exprt &q,
  bool holder = false,
  std::optional<perf_buckett> *bucket = nullptr)
{
  const irep_idt &identifier = q.identifier();
  const auto parameter = context.parameter_index.find(identifier);
  std::optional<goto_programt::const_targett> start;
  const auto definitions = context.definitions.find(identifier);
  if(definitions != context.definitions.end())
  {
    for(const auto &t : definitions->second)
    {
      if(loop.contains(t))
        continue;
      if(start.has_value())
        return {};
      start = t;
    }
  }
  std::optional<perf_patht> result;
  if(!start.has_value())
  {
    if(parameter == context.parameter_index.end())
      return {};
    result = perf_patht{};
    result->parameter = parameter->second;
  }
  else if((*start)->is_assign())
  {
    result = context.value_path((*start)->assign_rhs());
    if(bucket != nullptr)
      *bucket = perf_bucket_of(context, (*start)->assign_rhs());
  }
  else if((*start)->is_function_call())
  {
    // q = first(list), with an accessor returning a member of its argument
    const function_summaryt *summary =
      context.body_summary(perf_callee_name((*start)->call_function()));
    const auto &arguments = (*start)->call_arguments();
    if(
      summary == nullptr || !summary->returns_load.has_value() ||
      summary->returns_load->parameter >= arguments.size())
    {
      return {};
    }
    const exprt &argument = arguments[summary->returns_load->parameter];
    const auto object = context.value_path(argument);
    if(!object.has_value())
      return {};
    const auto load = perf_substitute(*summary->returns_load, *object);
    if(!load.has_value())
      return {};
    result = *load + perf_path_stept{true, {}};
    if(bucket != nullptr)
      *bucket = perf_bucket_of(context, argument);
  }
  if(holder && result.has_value())
    result = *result + perf_path_stept{true, {}};
  return result;
}

/// \return the location number of an instruction outside \p loop that
///   writes member \p link through cursor \p q (appends after the last
///   element), or, for a holder walk, writes through the holder
///   (`*ph = n`), if there is one
static std::optional<unsigned> links_after(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  const list_walkt &walk)
{
  const symbol_exprt &q = walk.cursor;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(loop.contains(t) || !t->is_assign())
      continue;
    const exprt &lhs = t->assign_lhs();
    // `*ph = node` links a node (a variable: not `*ph = (*ph)->next`, which
    // unlinks one, nor NULL, which truncates the list).
    if(
      walk.holder && lhs.id() == ID_dereference &&
      skip_typecast(to_dereference_expr(lhs).pointer()) == q &&
      skip_typecast(t->assign_rhs()).id() == ID_symbol)
    {
      return t->location_number;
    }
    if(
      !walk.holder && lhs.id() == ID_member &&
      to_member_expr(lhs).struct_op().id() == ID_dereference &&
      skip_typecast(
        to_dereference_expr(to_member_expr(lhs).struct_op()).pointer()) == q &&
      perf_member_field(lhs, context.ns) == walk.link)
    {
      return t->location_number;
    }
  }
  return {};
}

/// \return the location number of the instruction that links a node
///   after the node that a trailing pointer of \p walk stops at, if the
///   function does so: a local that \p loop only
///   assigns the cursor to (`last = q; q = q->next;`), and after the loop
///   `last->next = node` with a variable `node`. This is an insertion into
///   a sorted list: the walk stops at the insertion point, so in the worst
///   case (all keys equal) it walks the whole list, and the list grows.
static std::optional<unsigned> links_behind(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  const list_walkt &walk)
{
  if(walk.holder)
    return {};
  const symbol_exprt &q = walk.cursor;
  std::set<irep_idt> trailing;
  for(const auto &entry : context.definitions)
  {
    bool in_loop = false;
    bool all = true;
    for(const auto &d : entry.second)
    {
      if(!loop.contains(d))
        continue;
      in_loop = true;
      all &= d->is_assign() && skip_typecast(d->assign_rhs()) == q;
    }
    if(in_loop && all && entry.first != q.identifier())
      trailing.insert(entry.first);
  }
  if(trailing.empty())
    return {};
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(loop.contains(t) || !t->is_assign())
      continue;
    const exprt &lhs = t->assign_lhs();
    if(
      lhs.id() != ID_member ||
      to_member_expr(lhs).struct_op().id() != ID_dereference ||
      skip_typecast(t->assign_rhs()).id() != ID_symbol ||
      !(perf_member_field(lhs, context.ns) == walk.link))
    {
      continue;
    }
    const exprt &node = skip_typecast(
      to_dereference_expr(to_member_expr(lhs).struct_op()).pointer());
    if(
      node.id() == ID_symbol &&
      trailing.count(to_symbol_expr(node).identifier()) != 0)
    {
      return t->location_number;
    }
  }
  return {};
}

/// \return the parameters that \p loop scans as arrays: it reads through a
///   pointer that changes in the loop and points into exactly one
///   parameter's object
static std::set<std::size_t>
array_scans(const function_contextt &context, const natural_loopst::loopt &loop)
{
  std::set<irep_idt> assigned;
  for(const auto &t : loop)
  {
    if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
      assigned.insert(to_symbol_expr(t->assign_lhs()).identifier());
    else if(t->is_function_call() && t->call_lhs().id() == ID_symbol)
      assigned.insert(to_symbol_expr(t->call_lhs()).identifier());
  }
  std::set<std::size_t> traversed;
  for(const auto &t : loop)
  {
    std::vector<exprt> dereferences;
    for(const auto &read : perf_read_expressions(*t))
      perf_collect_dereferences(read, dereferences);
    for(const auto &pointer : dereferences)
    {
      bool varies = false;
      for(const auto &id : find_symbol_identifiers(pointer))
        varies |= assigned.count(id) != 0;
      if(!varies)
        continue;
      const pointer_targetst target = context.targets(t, pointer);
      if(!target.unknown && target.parameters.size() == 1)
        traversed.insert(*target.parameters.begin());
    }
  }
  return traversed;
}

/// \return the integer parameter that bounds \p loop, if exactly one
///   occurs in its exit conditions
static std::optional<std::size_t> length_parameter(
  const function_contextt &context,
  const natural_loopst::loopt &loop)
{
  std::set<std::size_t> length_parameters;
  for(const auto &t : loop)
  {
    if(!t->is_goto() || !t->has_condition())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    if(!exits)
      continue;
    for(const auto &id : find_symbol_identifiers(t->condition()))
    {
      const auto parameter = context.parameter_index.find(id);
      if(
        parameter != context.parameter_index.end() &&
        context.ns.lookup(id).type.id() != ID_pointer)
      {
        length_parameters.insert(parameter->second);
      }
    }
  }
  if(length_parameters.size() != 1)
    return {};
  return *length_parameters.begin();
}

/// \return +1 if all assignments to \p counter in \p loop increase it by a
///   constant, -1 if all decrease it by a constant, 0 otherwise (also if
///   the loop does not assign it)
static int counter_direction(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  const irep_idt &counter)
{
  const auto definitions = context.definitions.find(counter);
  if(definitions == context.definitions.end())
    return 0;
  int direction = 0;
  for(const auto &t : definitions->second)
  {
    if(!loop.contains(t))
      continue;
    if(!t->is_assign())
      return 0;
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(
      (rhs.id() != ID_plus && rhs.id() != ID_minus) ||
      rhs.operands().size() != 2)
      return 0;
    const exprt &a = skip_typecast(to_binary_expr(rhs).op0());
    const exprt &b = skip_typecast(to_binary_expr(rhs).op1());
    auto is_counter = [&counter](const exprt &e) {
      return e.id() == ID_symbol && to_symbol_expr(e).identifier() == counter;
    };
    const exprt *amount = nullptr;
    if(is_counter(a))
      amount = &b;
    else if(rhs.id() == ID_plus && is_counter(b))
      amount = &a;
    if(amount == nullptr)
      return 0;
    const auto value = numeric_cast<mp_integer>(*amount);
    if(!value.has_value() || *value == 0)
      return 0;
    // An unsigned decrement may appear as the addition of a large constant.
    bool increases = (rhs.id() == ID_plus) == (*value > 0);
    if(
      rhs.id() == ID_plus && amount->type().id() == ID_unsignedbv &&
      *value >= power(2, to_unsignedbv_type(amount->type()).get_width() - 1))
    {
      increases = false;
    }
    const int d = increases ? 1 : -1;
    if(direction != 0 && d != direction)
      return 0;
    direction = d;
  }
  return direction;
}

/// Decompose \p condition, or its negation if not \p polarity, into a
/// relation \p id between \p lhs and \p rhs.
/// \return false if it is not a comparison
static bool relation_of(
  const exprt &condition,
  bool polarity,
  irep_idt &id,
  exprt &lhs,
  exprt &rhs)
{
  const exprt &c = skip_typecast(condition);
  if(c.id() == ID_not)
    return relation_of(to_not_expr(c).op(), !polarity, id, lhs, rhs);
  if(
    c.id() != ID_lt && c.id() != ID_le && c.id() != ID_gt && c.id() != ID_ge &&
    c.id() != ID_equal && c.id() != ID_notequal)
  {
    // `while(count)`
    if(c.type().id() == ID_bool || c.id() != ID_symbol)
      return false;
    id = polarity ? ID_notequal : ID_equal;
    lhs = c;
    rhs = from_integer(0, c.type());
    return true;
  }
  static const std::map<irep_idt, irep_idt> negated{
    {ID_lt, ID_ge},
    {ID_ge, ID_lt},
    {ID_le, ID_gt},
    {ID_gt, ID_le},
    {ID_equal, ID_notequal},
    {ID_notequal, ID_equal}};
  id = polarity ? c.id() : negated.at(c.id());
  lhs = to_binary_expr(c).lhs();
  rhs = to_binary_expr(c).rhs();
  return true;
}

std::optional<perf_counted_boundt> perf_counted_bound(
  const function_contextt &context,
  const natural_loopst::loopt &loop)
{
  std::set<irep_idt> assigned;
  for(const auto &t : loop)
  {
    if(t->is_assign() && t->assign_lhs().id() == ID_symbol)
      assigned.insert(to_symbol_expr(t->assign_lhs()).identifier());
    else if(t->is_function_call() && t->call_lhs().id() == ID_symbol)
      assigned.insert(to_symbol_expr(t->call_lhs()).identifier());
  }
  static const std::map<irep_idt, irep_idt> swapped{
    {ID_lt, ID_gt},
    {ID_gt, ID_lt},
    {ID_le, ID_ge},
    {ID_ge, ID_le},
    {ID_equal, ID_equal},
    {ID_notequal, ID_notequal}};
  const auto end = context.goto_function.body.instructions.end();
  for(const auto &t : loop)
  {
    if(!t->is_goto() || !t->has_condition() || t->targets.size() != 1)
      continue;
    const bool jump_exits = !loop.contains(t->get_target());
    const auto next = std::next(t);
    const bool fall_exits = next == end || !loop.contains(next);
    if(jump_exits == fall_exits)
      continue;
    // The condition under which the loop continues at t.
    irep_idt id;
    exprt a, b;
    if(!relation_of(t->condition(), !jump_exits, id, a, b))
      continue;
    for(int swap = 0; swap < 2; ++swap)
    {
      if(swap == 1)
      {
        std::swap(a, b);
        id = swapped.at(id);
      }
      const exprt &counter = skip_typecast(a);
      if(counter.id() != ID_symbol)
        continue;
      const irep_idt &name = to_symbol_expr(counter).identifier();
      if(context.is_global(name) || context.is_dirty(name))
        continue;
      const int direction = counter_direction(context, loop, name);
      if(
        direction > 0 && (id == ID_lt || id == ID_le || id == ID_notequal) &&
        !has_symbol_expr(b, name, false))
      {
        // The bound must be the same in every iteration.
        bool varies = false;
        for(const auto &symbol : find_symbol_identifiers(b))
          varies |= assigned.count(symbol) != 0;
        if(varies)
          continue;
        return perf_counted_boundt{name, {b}};
      }
      if(
        direction < 0 && (id == ID_gt || id == ID_ge || id == ID_notequal) &&
        skip_typecast(b).is_constant())
      {
        // Counting down from the initial values.
        perf_counted_boundt result{name, {}};
        const auto definitions = context.definitions.find(name);
        bool valid = true;
        for(const auto &d : definitions->second)
        {
          if(loop.contains(d))
            continue;
          if(!d->is_assign())
            valid = false;
          else
            result.bounds.push_back(d->assign_rhs());
        }
        if(result.bounds.empty() && context.parameter_index.count(name) != 0)
          result.bounds.push_back(counter);
        if(valid && !result.bounds.empty())
          return result;
      }
    }
  }
  return {};
}

std::optional<perf_buckett>
perf_bucket_of(const function_contextt &context, const exprt &expr)
{
  std::optional<perf_buckett> result;
  std::size_t steps = 0;
  std::set<irep_idt> visited;
  auto variable_index = [](const exprt &index)
  { return !skip_typecast(index).is_constant(); };
  std::function<void(const exprt &, std::size_t)> search =
    [&](const exprt &full, std::size_t depth)
  {
    if(result.has_value() || depth > 8 || ++steps > 64)
      return;
    const exprt &e = skip_typecast(full);
    if(e.id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(e).identifier();
      if(!visited.insert(identifier).second)
        return;
      if(const auto definition = context.single_definition(identifier))
        search((*definition)->assign_rhs(), depth + 1);
      return;
    }
    if(
      e.id() == ID_index && variable_index(to_index_expr(e).index()) &&
      to_index_expr(e).array().type().id() == ID_array)
    {
      if(const auto path = context.lvalue_path(to_index_expr(e).array()))
      {
        result = perf_buckett{*path, true};
        return;
      }
    }
    if(
      e.id() == ID_plus && e.type().id() == ID_pointer &&
      e.operands().size() == 2)
    {
      for(std::size_t i = 0; i < 2; ++i)
      {
        const exprt &pointer = skip_typecast(e.operands()[i]);
        if(
          pointer.type().id() != ID_pointer ||
          !variable_index(e.operands()[1 - i]))
        {
          continue;
        }
        if(
          pointer.id() == ID_address_of &&
          to_address_of_expr(pointer).object().id() == ID_index)
        {
          // An array that decays to a pointer to its first element.
          const exprt &array =
            to_index_expr(to_address_of_expr(pointer).object()).array();
          if(const auto path = context.lvalue_path(array))
          {
            result = perf_buckett{*path, true};
            return;
          }
        }
        if(const auto path = context.lvalue_path(pointer))
        {
          result = perf_buckett{*path, false};
          return;
        }
      }
    }
    for(const auto &op : e.operands())
      search(op, depth + 1);
  };
  search(expr, 0);
  return result;
}

/// A function that saves an integer field and restores it (`old = P; P = 0;
/// ...; P = old;`, as around a nested run of the same algorithm) leaves it
/// as it was: remove it from the fields that \p facts says are reset or
/// decreased.
static void
find_restored_fields(const function_contextt &context, perf_body_factst &facts)
{
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_assign())
      continue;
    const exprt &lhs = t->assign_lhs();
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(
      (lhs.type().id() != ID_signedbv && lhs.type().id() != ID_unsignedbv) ||
      rhs.id() != ID_symbol)
    {
      continue;
    }
    const auto path = context.lvalue_path(lhs);
    const auto saved =
      context.single_definition(to_symbol_expr(rhs).identifier());
    if(
      path.has_value() && saved.has_value() &&
      reads_path(context, (*saved)->assign_rhs(), *path))
    {
      facts.restored_fields.insert(*path);
      facts.reset_fields.erase(*path);
      facts.shrunk_fields.erase(*path);
    }
  }
}

static bool fresh_pointer(
  const function_contextt &context,
  const exprt &pointer,
  std::set<irep_idt> &visiting);

/// Record in \p facts the lists into whose head holder the function stores
/// a node whose link it also writes (`n->next = h->first; h->first = n;`,
/// or the first node of an empty list): the node is a parameter, or fresh
/// memory.
static void
find_list_insertions(const function_contextt &context, perf_body_factst &facts)
{
  // Head holders set to NULL: the list is emptied.
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(
      !t->is_assign() || t->assign_lhs().type().id() != ID_pointer ||
      (t->assign_lhs().id() != ID_member &&
       t->assign_lhs().id() != ID_dereference &&
       (t->assign_lhs().id() != ID_symbol ||
        !context.is_global_root(
          to_symbol_expr(t->assign_lhs()).identifier()))) ||
      !(skip_typecast(t->assign_rhs()).is_zero() ||
        (t->assign_rhs().is_constant() &&
         to_constant_expr(t->assign_rhs()).is_null_pointer())))
    {
      continue;
    }
    const auto holder = context.lvalue_path(t->assign_lhs());
    if(!holder.has_value() || !perf_summary_root(*holder))
      continue;
    if(const auto list = *holder + perf_path_stept{true, {}})
      facts.reset_lists.insert(*list);
  }
  // The pointers through which the function writes a link: a member of the
  // pointer's own type.
  std::set<irep_idt> linked;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_assign() || t->assign_lhs().id() != ID_member)
      continue;
    const member_exprt &lhs = to_member_expr(t->assign_lhs());
    if(lhs.struct_op().id() != ID_dereference)
      continue;
    const exprt &node =
      skip_typecast(to_dereference_expr(lhs.struct_op()).pointer());
    if(node.id() == ID_symbol && lhs.type() == node.type())
      linked.insert(to_symbol_expr(node).identifier());
  }
  if(linked.empty())
    return;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_assign() || facts.once.count(t->location_number) != 0)
      continue;
    const exprt &lhs = t->assign_lhs();
    const exprt &rhs = skip_typecast(t->assign_rhs());
    const bool global_holder =
      lhs.id() == ID_symbol &&
      context.is_global_root(to_symbol_expr(lhs).identifier());
    if(
      (lhs.id() != ID_member && lhs.id() != ID_dereference &&
       lhs.id() != ID_index && !global_holder) ||
      rhs.id() != ID_symbol || lhs.type() != rhs.type() ||
      linked.count(to_symbol_expr(rhs).identifier()) == 0)
    {
      continue;
    }
    // Not the node's own link.
    if(
      lhs.id() == ID_member &&
      to_member_expr(lhs).struct_op().id() == ID_dereference &&
      skip_typecast(
        to_dereference_expr(to_member_expr(lhs).struct_op()).pointer()) == rhs)
    {
      continue;
    }
    const pointer_targetst node = context.targets(t, rhs);
    const auto parameter =
      context.parameter_index.find(to_symbol_expr(rhs).identifier());
    std::set<irep_idt> visiting;
    const bool own_node = (parameter != context.parameter_index.end() &&
                           context.definitions.count(parameter->first) == 0) ||
                          (!node.unknown && node.heap && !node.foreign) ||
                          fresh_pointer(context, rhs, visiting);
    if(!own_node)
      continue;
    const auto holder = context.lvalue_path(lhs);
    if(!holder.has_value() || !perf_summary_root(*holder))
      continue;
    if(const auto list = *holder + perf_path_stept{true, {}})
    {
      facts.grown_lists.insert(*list);
      facts.growth_sites[*list].insert(t->location_number);
    }
  }
}

/// Record in \p facts if the function returns the pointer stored at one
/// location rooted at a parameter (or NULL): an accessor such as
/// `next(n) { return n->next; }`.
static void
find_returns_load(const function_contextt &context, perf_body_factst &facts)
{
  std::optional<perf_patht> result;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_set_return_value())
      continue;
    exprt value = skip_typecast(t->return_value());
    if(value.type().id() != ID_pointer)
      return;
    if(value.is_constant())
      continue;
    if(value.id() == ID_symbol)
    {
      const auto definition =
        context.single_definition(to_symbol_expr(value).identifier());
      if(!definition.has_value())
        return;
      value = skip_typecast((*definition)->assign_rhs());
    }
    if(value.id() != ID_member && value.id() != ID_dereference)
      return;
    const auto path = context.lvalue_path(value);
    if(
      !path.has_value() || path->root != perf_patht::roott::PARAMETER ||
      (result.has_value() && !(*result == *path)))
    {
      return;
    }
    result = path;
  }
  facts.returns_load = result;
}

/// Record the list walks of \p loop that start at an object reachable from
/// a parameter: as traversals (if they start at a member), as list appends
/// (if the function links after the last element), and as cursors.
/// \param [out] walked: the parameters whose object is the first element
/// \return true if the loop walks such a list
static bool list_walk_facts(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  std::set<std::size_t> &walked,
  perf_body_factst &facts)
{
  bool found = false;
  for(const auto &walk : list_walks(context, loop))
  {
    std::optional<perf_buckett> bucket;
    const auto start =
      walk_start(context, loop, walk.cursor, walk.holder, &bucket);
    if(!start.has_value() || !perf_summary_root(*start))
      continue;
    found = true;
    facts.cursors.emplace(
      walk.cursor.identifier(), std::make_pair(*start, walk.link));
    facts.own_cost.paths.insert(*start);
    if(bucket.has_value() && bucket->array.root == perf_patht::roott::PARAMETER)
      facts.buckets.emplace(*start, *bucket);
    // A list rooted at a global is a cost and, with a growth, a step (F7);
    // accumulations and traversals are facts about arguments.
    // A sorted insertion grows the list it walks (a step for F7, not an
    // append to the end for F4).
    if(const auto behind = links_behind(context, loop, walk))
    {
      facts.grown_lists.insert(*start);
      facts.append_sites[*start].insert(*behind);
    }
    const std::optional<unsigned> after = links_after(context, loop, walk);
    if(after.has_value())
      facts.append_sites[*start].insert(*after);
    if(start->root == perf_patht::roott::GLOBAL)
    {
      if(after.has_value())
        facts.grown_lists.insert(*start);
      continue;
    }
    if(after.has_value())
    {
      perf_accumulation_factt append;
      append.kind = perf_accumulationt::LIST_APPEND;
      append.object = *start;
      append.link = walk.link;
      facts.own_accumulations.push_back(append);
    }
    if(start->steps.empty())
    {
      walked.insert(start->parameter);
      continue;
    }
    perf_traversed_argumentt argument{start->parameter, {}, true};
    argument.path = start->steps;
    argument.link = walk.link;
    loop_reads(context, loop, argument);
    facts.own_traversal.arguments.push_back(argument);
    facts.own_traversal.list = true;
  }
  return found;
}

/// \return the integer locations that \p expr reads, also through local
///   variables with a single definition
static std::set<perf_patht>
read_locations(const function_contextt &context, const exprt &expr)
{
  std::set<perf_patht> result;
  std::size_t steps = 0;
  std::function<void(const exprt &)> collect = [&](const exprt &full)
  {
    if(++steps > 64)
      return;
    const exprt &e = skip_typecast(full);
    if(
      (e.id() == ID_member || e.id() == ID_dereference) &&
      (e.type().id() == ID_signedbv || e.type().id() == ID_unsignedbv))
    {
      if(const auto path = context.lvalue_path(e))
        result.insert(*path);
      return;
    }
    if(e.id() == ID_symbol)
    {
      if(
        const auto definition =
          context.single_definition(to_symbol_expr(e).identifier()))
      {
        collect((*definition)->assign_rhs());
      }
      return;
    }
    for(const auto &op : e.operands())
      collect(op);
  };
  collect(expr);
  return result;
}

/// \return true if \p t is reachable from the entry of \p body without
///   the edge from \p cut_from to \p cut_to
static bool reachable_without(
  const goto_programt &body,
  goto_programt::const_targett cut_from,
  goto_programt::const_targett cut_to,
  goto_programt::const_targett t)
{
  std::set<unsigned> seen{body.instructions.begin()->location_number};
  std::vector<goto_programt::const_targett> work{body.instructions.begin()};
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    if(current == t)
      return true;
    for(const auto &successor : body.get_successors(current))
    {
      if(current == cut_from && successor == cut_to)
        continue;
      if(seen.insert(successor->location_number).second)
        work.push_back(successor);
    }
  }
  return false;
}

/// \return the integer locations that \p expr multiplies by a constant of
///   at least 2 (a load factor: `count > 2 * size`)
static std::set<perf_patht>
multiplied_locations(const function_contextt &context, const exprt &expr)
{
  std::set<perf_patht> result;
  const exprt &e = skip_typecast(expr);
  if((e.id() == ID_mult || e.id() == ID_shl) && e.operands().size() == 2)
  {
    for(std::size_t i = 0; i < 2; ++i)
    {
      const auto factor =
        numeric_cast<mp_integer>(skip_typecast(e.operands()[i]));
      // `x * k` and `x << k`, and `1 << x` (an exponential capacity).
      if(factor.has_value() && (e.id() == ID_shl || *factor >= 2))
      {
        const auto read = read_locations(context, e.operands()[1 - i]);
        result.insert(read.begin(), read.end());
      }
    }
  }
  for(const auto &op : e.operands())
  {
    const auto inner = multiplied_locations(context, op);
    result.insert(inner.begin(), inner.end());
  }
  return result;
}

/// \return true if \p t only runs when a branch compares one of \p paths
///   (a size; any integer location if \p paths is empty) with a capacity:
///   a location that the function grows geometrically, or a multiple of a
///   location (a load factor). Such code resizes a growable array or a hash
///   table, amortised constant per added element.
static bool capacity_guarded(
  const function_contextt &context,
  const perf_body_factst &facts,
  goto_programt::const_targett t,
  const std::set<perf_patht> &paths)
{
  const goto_programt &body = context.goto_function.body;
  forall_goto_program_instructions(g, body)
  {
    if(
      !g->is_goto() || !g->has_condition() || g->targets.size() != 1 ||
      std::next(g) == body.instructions.end() ||
      g->get_target() == std::next(g))
    {
      continue;
    }
    bool size = false;
    bool capacity = false;
    const auto multiplied = multiplied_locations(context, g->condition());
    for(const auto &path : read_locations(context, g->condition()))
    {
      const bool is_capacity =
        facts.scaled_fields.count(path) != 0 || multiplied.count(path) != 0;
      if(is_capacity)
        capacity = true;
      else if(paths.empty() || paths.count(path) != 0)
        size = true;
    }
    if(!size || !capacity)
      continue;
    for(const auto &edge : {g->get_target(), std::next(g)})
    {
      if(!reachable_without(body, g, edge, t))
        return true;
    }
  }
  return false;
}

/// \return what the trip count of a counted loop with bound \p bound is
///   linear in: the parameter, if \p bound is an integer parameter (also
///   one that the loop counts down), else the terms \p bound grows with
static perf_value_termst
bound_terms(const function_contextt &context, const exprt &bound)
{
  const exprt &b = skip_typecast(bound);
  if(b.id() == ID_symbol)
  {
    const auto parameter =
      context.parameter_index.find(to_symbol_expr(b).identifier());
    if(parameter != context.parameter_index.end())
    {
      perf_value_termst terms;
      terms.parameters.insert(parameter->second);
      return terms;
    }
  }
  // `end - start` with both read from the same location (a cursor and a
  // copy of it taken earlier) is the length of a window, which does not grow
  // with the location.
  const exprt expanded = skip_typecast(expand(context, bound, 0));
  if(expanded.id() == ID_minus && expanded.operands().size() == 2)
  {
    perf_value_termst minuend =
      depends(context, to_minus_expr(expanded).op0(), true);
    const perf_value_termst subtrahend =
      depends(context, to_minus_expr(expanded).op1());
    for(const auto &path : subtrahend.paths)
      minuend.paths.erase(path);
    for(const auto parameter : subtrahend.parameters)
      minuend.parameters.erase(parameter);
    return minuend;
  }
  return depends(context, bound, true);
}

/// \return true if \p increment, as source text, is a positive integer
///   constant, possibly with a suffix such as `1u` (as constant_increment
///   of perf_detect_f7.cpp)
static bool positive_constant_text(const std::string &increment)
{
  std::size_t digits = 0;
  while(digits < increment.size() && std::isdigit(increment[digits]))
    ++digits;
  if(digits == 0 || increment.find_first_not_of('0') >= digits)
    return false;
  return increment.find_first_not_of("uUlL", digits) == std::string::npos;
}

/// \return the instructions of \p loop that grow location \p size by a
///   constant of at least 1: own-code growth sites, and calls whose
///   callee's summary grows the location by a constant through a pointer
///   argument
static std::set<unsigned> loop_growth_sites(
  const function_contextt &context,
  const perf_body_factst &facts,
  const natural_loopst::loopt &loop,
  const perf_patht &size)
{
  std::set<unsigned> in_loop;
  for(const auto &t : loop)
    in_loop.insert(t->location_number);
  std::set<unsigned> result;
  const auto own = facts.growth_sites.find(size);
  if(own != facts.growth_sites.end())
  {
    for(const auto n : own->second)
    {
      if(in_loop.count(n) != 0)
        result.insert(n);
    }
  }
  for(const auto &call : facts.calls)
  {
    if(in_loop.count(call.instruction->location_number) == 0)
      continue;
    const function_summaryt *callee = context.body_summary(call.callee);
    if(callee == nullptr)
      continue;
    for(const auto &grown : callee->grown_fields)
    {
      const perf_patht &path = grown.first;
      if(
        path.root != perf_patht::roott::PARAMETER ||
        path.parameter >= call.object.size() || !call.object[path.parameter])
      {
        continue;
      }
      const auto lifted = perf_substitute(path, *call.object[path.parameter]);
      if(positive_constant_text(grown.second) && lifted == size)
        result.insert(call.instruction->location_number);
    }
  }
  return result;
}

/// \return true if every cycle of \p loop through its header \p header
///   passes through one of the instructions \p sites (by location number)
static bool every_iteration_passes(
  const goto_programt &body,
  goto_programt::const_targett header,
  const natural_loopst::loopt &loop,
  const std::set<unsigned> &sites)
{
  if(sites.count(header->location_number) != 0)
    return true;
  std::set<unsigned> seen;
  std::vector<goto_programt::const_targett> work{header};
  while(!work.empty())
  {
    const auto t = work.back();
    work.pop_back();
    for(const auto &s : body.get_successors(t))
    {
      if(s == header)
        return false;
      if(
        !loop.contains(s) || sites.count(s->location_number) != 0 ||
        !seen.insert(s->location_number).second)
      {
        continue;
      }
      work.push_back(s);
    }
  }
  return true;
}

/// \return true if counted loop \p loop (header \p header) counts \p counter
///   up from the size of a collection to a bound, and every iteration grows
///   the collection by at least one item (`line = v.len(); while line <= n {
///   v.push(..); line += 1 }`, parcel_sourcemap's `SourceMap::ensure_lines`):
///   it runs only until the collection reaches the bound, so over all calls
///   it runs at most as often as it adds, and its cost is that of the growth
///   (as a fill of the new tail, perf_call_sitet::growth_arguments)
static bool counts_own_growth(
  const function_contextt &context,
  const perf_body_factst &facts,
  goto_programt::const_targett header,
  const natural_loopst::loopt &loop,
  const irep_idt &counter)
{
  // Counting down from the size (`i = v.len(); while i > 0 { v.push(..);
  // i -= 1 }`) adds as many items as there are: a cost linear in the size.
  if(counter_direction(context, loop, counter) <= 0)
    return false;
  const auto definitions = context.definitions.find(counter);
  if(definitions == context.definitions.end())
    return false;
  std::optional<perf_patht> size;
  for(const auto &d : definitions->second)
  {
    if(loop.contains(d))
      continue;
    if(!d->is_assign())
      return false;
    const auto path =
      context.lvalue_path(skip_typecast(expand(context, d->assign_rhs(), 0)));
    if(!path.has_value() || (size.has_value() && !(*size == *path)))
      return false;
    size = path;
  }
  if(!size.has_value())
    return false;
  const std::set<unsigned> sites =
    loop_growth_sites(context, facts, loop, *size);
  if(sites.empty())
    return false;
  const goto_programt &body = context.goto_function.body;
  return every_iteration_passes(body, header, loop, sites);
}

/// Record the cost of counted loop \p loop: linear in the locations and
/// parameters its bound depends on.
/// \return true if the bound depends on nothing else
static bool counted_loop_facts(
  const function_contextt &context,
  goto_programt::const_targett header,
  const natural_loopst::loopt &loop,
  perf_body_factst &facts)
{
  const auto bound = perf_counted_bound(context, loop);
  if(!bound.has_value())
    return false;
  // A loop that counts up from a size to the bound while it grows that size
  // costs what it adds.
  if(counts_own_growth(context, facts, header, loop, bound->counter))
    return true;
  bool known = true;
  std::optional<perf_buckett> bucket;
  std::set<perf_patht> paths;
  for(const auto &b : bound->bounds)
  {
    const perf_value_termst terms = bound_terms(context, b);
    known &=
      !terms.other && (!terms.paths.empty() || !terms.parameters.empty());
    paths.insert(terms.paths.begin(), terms.paths.end());
    facts.own_cost.parameters.insert(
      terms.parameters.begin(), terms.parameters.end());
    if(!bucket.has_value())
      bucket = perf_bucket_of(context, b);
  }
  // The copy loop of a growable array (amortised).
  if(capacity_guarded(context, facts, header, paths))
    return true;
  for(const auto &path : paths)
  {
    if(!perf_summary_root(path))
      continue;
    facts.own_cost.paths.insert(path);
    if(bucket.has_value() && bucket->array.root == perf_patht::roott::PARAMETER)
      facts.buckets.emplace(path, *bucket);
  }
  return known;
}

/// Find the loops of \p context's function that traverse a parameter, the
/// list appends they implement, and the cost of the loops.
static void
find_own_loops(const function_contextt &context, perf_body_factst &facts)
{
  natural_loopst loops;
  loops(context.goto_function.body);
  std::set<std::size_t> seen;
  bool single_scan = false;
  bool comparison_scan = false;
  perf_traversalt &dest = facts.own_traversal;

  for(const auto *loop_entry : iterating_loops(loops, context.ns))
  {
    const auto &loop = loop_entry->second;
    // The paths that this loop adds to own_cost.paths are walked at its
    // header (walk_sites).
    std::set<perf_patht> earlier;
    earlier.swap(facts.own_cost.paths);
    const std::set<std::size_t> earlier_parameters = facts.own_cost.parameters;
    const std::size_t member_walks = dest.arguments.size();
    std::set<std::size_t> walked;
    const bool walks = list_walk_facts(context, loop, walked, facts);
    single_scan |= dest.arguments.size() > member_walks;
    std::set<std::size_t> traversed = array_scans(context, loop);
    traversed.insert(walked.begin(), walked.end());
    const std::optional<std::size_t> length = length_parameter(context, loop);

    for(const auto index : traversed)
    {
      const bool list = walked.count(index) != 0;
      perf_patht object;
      object.parameter = index;
      facts.own_cost.paths.insert(object);
      if(seen.insert(index).second)
      {
        perf_traversed_argumentt argument{index, length, list};
        loop_reads(context, loop, argument);
        for(const auto &walk : list_walks(context, loop))
        {
          const auto start =
            walk_start(context, loop, walk.cursor, walk.holder);
          if(
            start.has_value() && start->steps.empty() &&
            start->root == perf_patht::roott::PARAMETER &&
            start->parameter == index)
          {
            argument.link = walk.link;
          }
        }
        dest.arguments.push_back(argument);
      }
      else if(list)
      {
        for(auto &argument : dest.arguments)
          argument.list |= argument.pointer == index;
      }
      dest.list |= list;
    }
    // A loop that scans two arguments in step is a comparison: it stops at
    // the first difference.
    if(traversed.size() == 1)
      single_scan = true;
    else if(traversed.size() >= 2)
      comparison_scan = true;
    const bool counted =
      counted_loop_facts(context, loop_entry->first, loop, facts);
    // A loop on a one-time path (it runs only while a flag is unset, and
    // the path sets it: `if self.cache.is_none() { walk; self.cache =
    // Some(..) }`) costs nothing per call.
    if(facts.once.count(loop_entry->first->location_number) != 0)
    {
      facts.own_cost.paths.swap(earlier);
      facts.own_cost.parameters = earlier_parameters;
      continue;
    }
    if(!walks && traversed.empty() && !counted)
      facts.own_cost.cost_class = perf_costt::classt::UNKNOWN;
    for(const auto &path : facts.own_cost.paths)
      facts.walk_sites[path].insert(loop_entry->first->location_number);
    facts.own_cost.paths.insert(earlier.begin(), earlier.end());
  }
  dest.comparison = comparison_scan && !single_scan;
}

/// \return true if call \p t returns fresh memory: a library allocator
///   (malloc, calloc, strdup, ..., not realloc), or a function whose
///   summary says it only returns fresh memory or NULL
static bool
fresh_call(const function_contextt &context, goto_programt::const_targett t)
{
  const irep_idt callee = perf_callee_name(t->call_function());
  if(callee.empty())
    return false;
  if(const auto effects = perf_library_effects(callee))
  {
    return effects->allocates && !effects->unknown &&
           effects->written_arguments.empty() &&
           !effects->written_arguments_from.has_value();
  }
  const function_summaryt *summary = context.body_summary(callee);
  return summary != nullptr && summary->returns_fresh;
}

/// \return true if \p pointer is a local variable of the function that
///   only holds memory allocated in the function (fresh_call), NULL, or an
///   offset into such memory (`m = (char *)block + k`): an object that did
///   not exist when the function was called
static bool fresh_pointer(
  const function_contextt &context,
  const exprt &pointer,
  std::set<irep_idt> &visiting)
{
  exprt p = skip_typecast(pointer);
  while((p.id() == ID_plus || p.id() == ID_minus) && p.operands().size() == 2 &&
        p.type().id() == ID_pointer)
  {
    p = skip_typecast(
      to_binary_expr(p).op0().type().id() == ID_pointer
        ? to_binary_expr(p).op0()
        : to_binary_expr(p).op1());
  }
  if(p.id() != ID_symbol)
    return false;
  const irep_idt &identifier = to_symbol_expr(p).identifier();
  if(
    context.is_global(identifier) || context.is_dirty(identifier) ||
    context.parameter_index.count(identifier) != 0)
  {
    return false;
  }
  const auto definitions = context.definitions.find(identifier);
  if(definitions == context.definitions.end() || definitions->second.empty())
    return false;
  if(!visiting.insert(identifier).second)
    return true;
  bool any = false;
  for(const auto &d : definitions->second)
  {
    if(d->is_function_call())
    {
      if(!fresh_call(context, d))
        return false;
      any = true;
      continue;
    }
    if(!d->is_assign())
      return false;
    const exprt &rhs = skip_typecast(d->assign_rhs());
    if(rhs.is_constant() && to_constant_expr(rhs).is_null_pointer())
      continue;
    if(rhs.is_zero())
      continue;
    if(!fresh_pointer(context, rhs, visiting))
      return false;
    any = true;
  }
  return any;
}

/// \return true if \p lhs is (part of) an object that a fresh pointer of
///   the function points to: writing it cannot modify memory that existed
///   before the call
static bool fresh_write(const function_contextt &context, const exprt &lhs)
{
  const exprt &root = perf_lhs_root(lhs);
  if(root.id() != ID_dereference)
    return false;
  std::set<irep_idt> visiting;
  return fresh_pointer(context, to_dereference_expr(root).pointer(), visiting);
}

/// Record the effects of instruction \p t that are not calls.
static void own_effects(
  const function_contextt &context,
  goto_programt::const_targett t,
  perf_body_factst &facts)
{
  if(t->is_assign())
  {
    // Initialising an object the function allocated writes no memory of
    // the caller (and stores no new pointer in an existing object).
    if(fresh_write(context, t->assign_lhs()))
      return;
    facts.own_effects.join(context.lhs_effect(t, t->assign_lhs()));
    // A pointer member set to something other than NULL.
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(
      t->assign_lhs().type().id() == ID_pointer && !rhs.is_zero() &&
      !(rhs.is_constant() && to_constant_expr(rhs).is_null_pointer()))
    {
      if(const auto field = perf_member_field(t->assign_lhs(), context.ns))
        facts.switched_fields.insert(*field);
    }
  }
  else if(t->is_other())
  {
    const irep_idt &statement = t->get_other().get_statement();
    if(statement == ID_printf || statement == ID_output)
      facts.own_effects.io = true;
    else if(
      statement == ID_array_set || statement == ID_array_copy ||
      statement == ID_array_replace)
    {
      facts.own_effects.join(
        context.write_effect(t, t->get_other().operands().front()));
    }
    else if(statement != ID_fence && statement != ID_expression)
      facts.own_effects.unknown = true;
  }
  else if(
    t->is_start_thread() || t->is_end_thread() || t->is_throw() ||
    t->is_catch())
  {
    facts.own_effects.unknown = true;
  }
}

/// \return the call site of call instruction \p t
static perf_call_sitet
make_call_site(const function_contextt &context, goto_programt::const_targett t)
{
  perf_call_sitet call;
  call.instruction = t;
  call.callee = perf_callee_name(t->call_function());
  call.targets = context.call_targets(t);
  // Writes through an argument of a struct type write its members, unless
  // the callee only reallocates or releases the block.
  const bool typed_writes = !perf_library_effects(call.callee).has_value() ||
                            perf_library_string_overwrite(call.callee);
  for(const auto &argument : t->call_arguments())
  {
    if(argument.type().id() == ID_pointer)
    {
      std::set<irep_idt> visiting;
      // Writes into memory the function allocated (`memset(p, 0, n)` after
      // `p = malloc(n)`) are not writes to the caller's memory.
      if(fresh_pointer(context, argument, visiting))
        call.argument_writes.emplace_back();
      else
        call.argument_writes.push_back(context.write_effect(t, argument));
      if(!typed_writes)
        call.argument_writes.back().written_fields.clear();
      const pointer_targetst target = context.targets(t, argument);
      if(!target.unknown && target.parameters.size() == 1)
        call.pointer_parameter.push_back(*target.parameters.begin());
      else
        call.pointer_parameter.push_back({});
      call.object.push_back(context.value_path(argument, false, t));
      call.value.emplace_back();
    }
    else
    {
      call.argument_writes.emplace_back();
      call.pointer_parameter.push_back({});
      call.object.emplace_back();
      perf_value_termst terms = depends(context, argument);
      // `end - start` with both read from the same location (a cursor and a
      // copy taken earlier) is the length of a window, which does not grow
      // with the location (a tokenizer's current token).
      const exprt expanded = skip_typecast(expand(context, argument, 0));
      if(expanded.id() == ID_minus && expanded.operands().size() == 2)
      {
        const perf_value_termst minuend =
          depends(context, to_minus_expr(expanded).op0());
        const perf_value_termst subtrahend =
          depends(context, to_minus_expr(expanded).op1());
        for(const auto &path : subtrahend.paths)
        {
          if(minuend.paths.count(path) != 0)
            terms.paths.erase(path);
        }
      }
      call.value.push_back(std::move(terms));
    }
    const exprt &value = skip_typecast(argument);
    std::optional<std::size_t> value_parameter;
    if(value.id() == ID_symbol)
    {
      const auto parameter =
        context.parameter_index.find(to_symbol_expr(value).identifier());
      if(parameter != context.parameter_index.end())
        value_parameter = parameter->second;
    }
    call.value_parameter.push_back(value_parameter);
  }
  return call;
}

/// \return true if the result of call \p call is stored (possibly through a
///   local copy) to the location \p holder
static bool result_stored_to(
  const function_contextt &context,
  goto_programt::const_targett call,
  const perf_patht &holder)
{
  const exprt &result = call->call_lhs();
  if(result.is_nil())
    return false;
  if(context.lvalue_path(result) == holder)
    return true;
  if(result.id() != ID_symbol)
    return false;
  std::set<irep_idt> copies{to_symbol_expr(result).identifier()};
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_assign())
      continue;
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(
      rhs.id() != ID_symbol ||
      copies.count(to_symbol_expr(rhs).identifier()) == 0)
      continue;
    if(context.lvalue_path(t->assign_lhs()) == holder)
      return true;
    if(t->assign_lhs().id() == ID_symbol)
      copies.insert(to_symbol_expr(t->assign_lhs()).identifier());
  }
  return false;
}

/// \return the block that pointer \p pointer, the argument of a realloc-like
///   call, denotes: the path of the object it points to, looking through a
///   local variable that is only assigned that object or realloc results
static std::optional<perf_patht>
block_path(const function_contextt &context, const exprt &pointer)
{
  if(const auto path = context.value_path(pointer))
    return path;
  const exprt &p = skip_typecast(pointer);
  if(p.id() != ID_symbol || context.is_dirty(to_symbol_expr(p).identifier()))
    return {};
  const auto definitions =
    context.definitions.find(to_symbol_expr(p).identifier());
  if(definitions == context.definitions.end())
    return {};
  std::optional<perf_patht> result;
  for(const auto &t : definitions->second)
  {
    if(t->is_function_call())
    {
      if(
        context.call_accumulator(perf_callee_name(t->call_function())) ==
        nullptr)
        return {};
      continue;
    }
    const exprt &rhs = skip_typecast(t->assign_rhs());
    // A copy of the result of a realloc-like call.
    if(rhs.id() == ID_symbol)
    {
      const auto source =
        context.definitions.find(to_symbol_expr(rhs).identifier());
      if(
        source != context.definitions.end() && source->second.size() == 1 &&
        source->second.front()->is_function_call() &&
        context.call_accumulator(
          perf_callee_name(source->second.front()->call_function())) != nullptr)
      {
        continue;
      }
    }
    const auto path = context.value_path(rhs);
    if(!path.has_value() || (result.has_value() && !(*result == *path)))
      return {};
    result = path;
  }
  return result;
}

/// \return the location that holds the pointer to \p object, if \p object
///   is the target of a pointer loaded from memory
static std::optional<perf_patht> holder_of(const perf_patht &object)
{
  if(
    object.steps.empty() || !object.steps.back().dereference ||
    !object.steps.back().field.tag.empty())
  {
    return {};
  }
  perf_patht holder = object;
  holder.steps.pop_back();
  return holder;
}

/// Record the accumulating calls of the body: string appends and list
/// appends to a parameter's object, and reallocations.
static void find_accumulating_call(
  const function_contextt &context,
  std::size_t index,
  perf_body_factst &facts)
{
  const perf_call_sitet &call = facts.calls[index];
  const perf_accumulatort *accumulator = context.call_accumulator(call.callee);
  if(accumulator == nullptr || accumulator->target >= call.object.size())
    return;
  const goto_programt::const_targett t = call.instruction;
  if(accumulator->kind == perf_accumulationt::REALLOC)
  {
    const auto block =
      block_path(context, t->call_arguments()[accumulator->target]);
    if(!block.has_value())
      return;
    perf_body_factst::reallocationt reallocation;
    reallocation.call = index;
    reallocation.block = *block;
    exprt size;
    for(const auto i : accumulator->size_arguments)
    {
      if(i >= t->call_arguments().size())
        return;
      const exprt &argument = t->call_arguments()[i];
      size = size.is_nil() ? argument : mult_exprt{size, argument};
      const perf_value_termst terms = depends(context, argument);
      reallocation.size.paths.insert(terms.paths.begin(), terms.paths.end());
      reallocation.size.parameters.insert(
        terms.parameters.begin(), terms.parameters.end());
      reallocation.size.other |= terms.other;
    }
    reallocation.geometric = perf_scales_variable(expand(context, size, 0));
    const auto holder = holder_of(*block);
    reallocation.stored_back =
      holder.has_value() && result_stored_to(context, t, *holder);
    facts.reallocations.push_back(reallocation);
    return;
  }
  const auto &object = call.object[accumulator->target];
  if(!object.has_value())
    return;
  const auto holder = holder_of(*object);
  bool stored = holder.has_value() && result_stored_to(context, t, *holder);
  if(
    accumulator->kind == perf_accumulationt::STRING_APPEND &&
    accumulator->in_place)
    stored = true;
  if(!stored || accumulator->kind == perf_accumulationt::STRING_CONCAT_NEW)
    return;
  perf_accumulation_factt fact;
  fact.kind = accumulator->kind;
  fact.object = *object;
  facts.own_accumulations.push_back(fact);
}

/// Record the cost of the calls of the body that is known from the library
/// tables.
static void library_call_cost(
  const function_contextt &context,
  const perf_call_sitet &call,
  perf_body_factst &facts)
{
  const auto &arguments = call.instruction->call_arguments();
  if(const auto length = perf_library_linear_cost_argument(call.callee))
  {
    if(*length < arguments.size() && call.growth_arguments.count(*length) == 0)
    {
      // Only the fields the length grows with: `n - pos` does not grow with
      // pos, and `alloc - head % alloc` not with head.
      const perf_value_termst terms =
        depends(context, arguments[*length], true);
      if(capacity_guarded(context, facts, call.instruction, terms.paths))
        return;
      facts.own_cost.paths.insert(terms.paths.begin(), terms.paths.end());
      facts.own_cost.parameters.insert(
        terms.parameters.begin(), terms.parameters.end());
    }
    return;
  }
  if(const auto *traversal = perf_library_traversal(call.callee))
  {
    for(const auto &argument : traversal->arguments)
    {
      if(argument.pointer < call.object.size() && call.object[argument.pointer])
        facts.own_cost.paths.insert(*call.object[argument.pointer]);
    }
  }
}

/// \return true if \p load (the value a variable \p id is assigned) reads
///   the free pointer of a bump allocator, which the function advances past
///   the block it returns: `m = p->d.last; ...; p->d.last = m + size;`
///   (nginx's pools): the block is no longer reachable from the allocator,
///   so it is fresh
static bool bump_allocation(
  const function_contextt &context,
  const exprt &load,
  const irep_idt &id)
{
  if(
    (load.id() != ID_member && load.id() != ID_dereference) ||
    load.type().id() != ID_pointer)
  {
    return false;
  }
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_assign() || t->assign_lhs() != load)
      continue;
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(rhs.id() != ID_plus || rhs.operands().size() != 2)
      continue;
    for(const auto &op : rhs.operands())
    {
      const exprt &o = skip_typecast(op);
      if(o.id() == ID_symbol && to_symbol_expr(o).identifier() == id)
        return true;
    }
  }
  return false;
}

/// Collect where returned pointers come from.
static void
find_return_sources(const function_contextt &context, perf_body_factst &facts)
{
  using sourcet = perf_return_sourcet;
  std::set<irep_idt> visiting;
  std::function<void(const exprt &, std::size_t)> sources =
    [&](const exprt &value_full, std::size_t depth)
  {
    exprt value = skip_typecast(value_full);
    // An offset into an object comes from where the object comes from.
    while((value.id() == ID_plus || value.id() == ID_minus) &&
          value.operands().size() == 2 && value.type().id() == ID_pointer)
    {
      value = skip_typecast(
        to_binary_expr(value).op0().type().id() == ID_pointer
          ? to_binary_expr(value).op0()
          : to_binary_expr(value).op1());
    }
    sourcet source;
    if(value.is_constant())
    {
      source.kind = sourcet::kindt::FRESH;
      facts.return_sources.push_back(source);
      return;
    }
    if(value.id() != ID_symbol || depth > 4)
    {
      facts.return_sources.push_back(source);
      return;
    }
    const irep_idt &id = to_symbol_expr(value).identifier();
    const auto definition = context.definitions.find(id);
    const auto parameter = context.parameter_index.find(id);
    if(definition == context.definitions.end())
    {
      if(parameter != context.parameter_index.end())
      {
        source.kind = sourcet::kindt::PARAMETER;
        source.parameter = parameter->second;
      }
      facts.return_sources.push_back(source);
      return;
    }
    if(!visiting.insert(id).second)
      return;
    for(const auto &t : definition->second)
    {
      if(t->is_assign())
      {
        const exprt &rhs = skip_typecast(t->assign_rhs());
        const auto symbols = find_symbol_identifiers(rhs);
        // `m = align(m)`: the same object.
        if(
          rhs.id() != ID_symbol && symbols.size() == 1 &&
          *symbols.begin() == id)
        {
          continue;
        }
        if(bump_allocation(context, rhs, id))
        {
          sourcet fresh;
          fresh.kind = sourcet::kindt::FRESH;
          facts.return_sources.push_back(fresh);
          continue;
        }
        sources(t->assign_rhs(), depth + 1);
        continue;
      }
      sourcet call_source;
      call_source.kind = sourcet::kindt::CALL_FRESH;
      call_source.callee = perf_callee_name(t->call_function());
      call_source.call = t;
      const auto &arguments = t->call_arguments();
      for(std::size_t i = 0; i < arguments.size(); ++i)
      {
        const exprt &argument = skip_typecast(arguments[i]);
        if(argument.id() != ID_symbol)
          continue;
        const auto p =
          context.parameter_index.find(to_symbol_expr(argument).identifier());
        if(p != context.parameter_index.end())
        {
          call_source.kind = sourcet::kindt::CALL;
          call_source.parameter = p->second;
          call_source.argument = i;
          break;
        }
      }
      facts.return_sources.push_back(call_source);
    }
    visiting.erase(id);
  };
  // A function that returns the cursor of a list walk (and otherwise only
  // NULL) returns the last element of the list.
  std::optional<std::pair<perf_patht, perf_fieldt>> last;
  bool only_last = true;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_set_return_value() || t->return_value().type().id() != ID_pointer)
      continue;
    sources(t->return_value(), 0);
    const exprt &value = skip_typecast(t->return_value());
    if(value.is_constant())
      continue;
    const auto cursor =
      value.id() == ID_symbol
        ? facts.cursors.find(to_symbol_expr(value).identifier())
        : facts.cursors.end();
    if(cursor == facts.cursors.end() || (last && last != cursor->second))
      only_last = false;
    else
      last = cursor->second;
  }
  if(only_last && last.has_value())
    facts.returns_last = last;
}

/// \return the local variables that hold the result of call \p call: its
///   left-hand side and the variables assigned copies of it
static std::set<irep_idt> result_copies(
  const function_contextt &context,
  goto_programt::const_targett call)
{
  std::set<irep_idt> copies;
  if(call->call_lhs().id() != ID_symbol)
    return copies;
  copies.insert(to_symbol_expr(call->call_lhs()).identifier());
  for(bool changed = true; changed;)
  {
    changed = false;
    forall_goto_program_instructions(t, context.goto_function.body)
    {
      if(!t->is_assign() || t->assign_lhs().id() != ID_symbol)
        continue;
      const exprt &rhs = skip_typecast(t->assign_rhs());
      if(
        rhs.id() == ID_symbol && copies.count(to_symbol_expr(rhs).identifier()))
        changed |=
          copies.insert(to_symbol_expr(t->assign_lhs()).identifier()).second;
    }
  }
  return copies;
}

/// Record list appends that link after the element returned by a callee
/// that walks to the end of a list: `last = get_last(list); last->next = x`.
static void find_appends_after_last(
  const function_contextt &context,
  perf_body_factst &facts)
{
  for(const auto &call : facts.calls)
  {
    const function_summaryt *callee = context.body_summary(call.callee);
    if(callee == nullptr || !callee->returns_last.has_value())
      continue;
    const perf_patht &start = callee->returns_last->first;
    const perf_fieldt &link = callee->returns_last->second;
    if(start.root != perf_patht::roott::PARAMETER)
      continue;
    if(start.parameter >= call.object.size() || !call.object[start.parameter])
      continue;
    const perf_patht &argument = *call.object[start.parameter];
    if(argument.root != perf_patht::roott::PARAMETER)
      continue;
    const auto object = perf_substitute(start, argument);
    if(!object.has_value())
      continue;
    const std::set<irep_idt> copies = result_copies(context, call.instruction);
    forall_goto_program_instructions(t, context.goto_function.body)
    {
      if(!t->is_assign() || t->assign_lhs().id() != ID_member)
        continue;
      const exprt &struct_op = to_member_expr(t->assign_lhs()).struct_op();
      if(struct_op.id() != ID_dereference)
        continue;
      const exprt &pointer =
        skip_typecast(to_dereference_expr(struct_op).pointer());
      if(
        pointer.id() == ID_symbol &&
        copies.count(to_symbol_expr(pointer).identifier()) != 0 &&
        perf_member_field(t->assign_lhs(), context.ns) == link)
      {
        perf_accumulation_factt fact;
        fact.kind = perf_accumulationt::LIST_APPEND;
        fact.object = *object;
        fact.link = link;
        fact.via = call.callee;
        facts.own_accumulations.push_back(fact);
        break;
      }
    }
  }
}

/// \return the counter that \p expr reads: an integer member, dereference
///   or array element, or a variable that is not a copy, looking through
///   local copies (variables with a single definition) and constant offsets
///   (`n + 1`)
static std::optional<exprt>
counter_of(const function_contextt &context, const exprt &expr, int depth)
{
  if(depth > 4)
    return {};
  const exprt &e = skip_typecast(expr);
  if(e.type().id() != ID_signedbv && e.type().id() != ID_unsignedbv)
    return {};
  if(e.id() == ID_member || e.id() == ID_dereference || e.id() == ID_index)
    return e;
  if(e.id() == ID_symbol)
  {
    if(
      const auto definition =
        context.single_definition(to_symbol_expr(e).identifier()))
    {
      return counter_of(context, (*definition)->assign_rhs(), depth + 1);
    }
    return e;
  }
  if(
    (e.id() == ID_plus || e.id() == ID_minus) && e.operands().size() == 2 &&
    skip_typecast(to_binary_expr(e).op1()).is_constant())
  {
    return counter_of(context, to_binary_expr(e).op0(), depth + 1);
  }
  if(
    e.id() == ID_plus && e.operands().size() == 2 &&
    skip_typecast(to_binary_expr(e).op0()).is_constant())
  {
    return counter_of(context, to_binary_expr(e).op1(), depth + 1);
  }
  return {};
}

/// \return the limit that \p expr reads: a constant of at least 2, an
///   integer member, or an element of an array member at a constant index,
///   looking through local copies
static std::optional<exprt>
limit_of(const function_contextt &context, const exprt &expr, int depth)
{
  if(depth > 4)
    return {};
  const exprt &e = skip_typecast(expr);
  // Constants, also as written (`44 / 4` for `ArraySize(aiCur)`).
  const exprt constant = e.is_constant() || !find_symbols(e).empty() ||
                             has_subexpr(e, ID_dereference)
                           ? e
                           : simplify_expr(e, context.ns);
  if(constant.is_constant())
  {
    const auto value = numeric_cast<mp_integer>(constant);
    if(value.has_value() && *value >= 2)
      return constant;
    return {};
  }
  if(e.type().id() != ID_signedbv && e.type().id() != ID_unsignedbv)
    return {};
  if(e.id() == ID_member)
    return e;
  if(
    e.id() == ID_index && to_index_expr(e).array().id() == ID_member &&
    skip_typecast(to_index_expr(e).index()).is_constant())
  {
    return e;
  }
  if(e.id() == ID_symbol)
  {
    if(
      const auto definition =
        context.single_definition(to_symbol_expr(e).identifier()))
    {
      return limit_of(context, (*definition)->assign_rhs(), depth + 1);
    }
  }
  return {};
}

std::vector<perf_limit_testt> perf_limit_tests(
  const function_contextt &context,
  goto_programt::const_targett g)
{
  std::vector<perf_limit_testt> result;
  if(!g->is_goto() || !g->has_condition() || g->targets.size() != 1)
    return result;
  const auto jump = g->get_target();
  const auto next = std::next(g);
  if(jump == next)
    return result;
  // What the condition implies about counters and limits when it has the
  // value `value`, on edge `edge`.
  std::function<void(const exprt &, bool, goto_programt::const_targett)>
    implied = [&](const exprt &c, bool value, goto_programt::const_targett edge)
  {
    const exprt &e = skip_typecast(c);
    if(e.id() == ID_not)
    {
      implied(to_not_expr(e).op(), !value, edge);
      return;
    }
    if((e.id() == ID_and && value) || (e.id() == ID_or && !value))
    {
      for(const auto &op : e.operands())
        implied(op, value, edge);
      return;
    }
    if(
      e.id() != ID_lt && e.id() != ID_le && e.id() != ID_gt &&
      e.id() != ID_ge && e.id() != ID_equal && e.id() != ID_notequal)
    {
      return;
    }
    const binary_exprt &relation = to_binary_expr(e);
    for(std::size_t side = 0; side < 2; ++side)
    {
      const auto counter = counter_of(context, relation.operands()[side], 0);
      const auto limit = limit_of(context, relation.operands()[1 - side], 0);
      if(!counter.has_value() || !limit.has_value() || *counter == *limit)
        continue;
      // Whether the counter is below the limit when the relation holds.
      bool below_if_true;
      if(e.id() == ID_notequal)
        below_if_true = true;
      else if(e.id() == ID_equal)
        below_if_true = false;
      else
      {
        const bool less = e.id() == ID_lt || e.id() == ID_le;
        below_if_true = side == 0 ? less : !less;
      }
      if(below_if_true == value)
        result.push_back({*counter, *limit, edge});
    }
  };
  implied(g->condition(), true, jump);
  implied(g->condition(), false, next);
  return result;
}

std::set<unsigned> perf_reachable_without(
  const goto_programt &body,
  goto_programt::const_targett from,
  goto_programt::const_targett to)
{
  std::set<unsigned> seen;
  if(body.instructions.empty())
    return seen;
  seen.insert(body.instructions.begin()->location_number);
  std::vector<goto_programt::const_targett> work{body.instructions.begin()};
  while(!work.empty())
  {
    const auto current = work.back();
    work.pop_back();
    for(const auto &successor : body.get_successors(current))
    {
      if(current == from && successor == to)
        continue;
      if(seen.insert(successor->location_number).second)
        work.push_back(successor);
    }
  }
  return seen;
}

/// \return the value of \p expr if it is a constant or a shift of constants
///   (`1 << 3`, as flag masks are written)
static std::optional<mp_integer> constant_value(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(const auto value = numeric_cast<mp_integer>(e))
    return value;
  if(e.id() == ID_shl && e.operands().size() == 2)
  {
    const auto value = constant_value(to_binary_expr(e).op0());
    const auto distance = constant_value(to_binary_expr(e).op1());
    if(
      value.has_value() && distance.has_value() && *distance >= 0 &&
      *distance < 64)
    {
      return *value * power(2, *distance);
    }
  }
  return {};
}

/// \return the test of bits of a flag parameter that \p condition makes
///   (`flags & F`, `(flags & F) != 0` and their negations), and whether the
///   bits are set when \p condition holds
static std::optional<std::pair<perf_flag_conditiont, bool>>
flag_test(const function_contextt &context, const exprt &condition)
{
  bool set_if_true = true;
  const exprt *e = &skip_typecast(condition);
  while(e->id() == ID_not)
  {
    set_if_true = !set_if_true;
    e = &skip_typecast(to_not_expr(*e).op());
  }
  if(
    (e->id() == ID_notequal || e->id() == ID_equal) &&
    skip_typecast(to_binary_expr(*e).op1()).is_zero())
  {
    set_if_true = e->id() == ID_notequal ? set_if_true : !set_if_true;
    e = &skip_typecast(to_binary_expr(*e).op0());
  }
  if(e->id() != ID_bitand || e->operands().size() != 2)
    return {};
  const exprt *flags = &skip_typecast(to_bitand_expr(*e).op0());
  const auto mask = constant_value(to_bitand_expr(*e).op1());
  if(!mask.has_value() || *mask == 0 || flags->id() != ID_symbol)
    return {};
  const irep_idt &identifier = to_symbol_expr(*flags).identifier();
  const auto parameter = context.parameter_index.find(identifier);
  if(
    parameter == context.parameter_index.end() ||
    context.definitions.count(identifier) != 0)
  {
    return {};
  }
  return std::make_pair(
    perf_flag_conditiont{parameter->second, *mask}, set_if_true);
}

std::optional<bool> perf_flag_set(const exprt &argument, const mp_integer &mask)
{
  const exprt &e = skip_typecast(argument);
  if(const auto value = constant_value(e))
    return bitwise_and(*value, mask) != 0;
  if(e.id() == ID_bitor)
  {
    bool all_clear = true;
    for(const auto &op : e.operands())
    {
      const std::optional<bool> v = perf_flag_set(op, mask);
      if(v == true)
        return true;
      all_clear &= v == false;
    }
    return all_clear ? std::optional<bool>{false} : std::optional<bool>{};
  }
  if(e.id() == ID_bitand)
  {
    for(const auto &op : e.operands())
    {
      if(perf_flag_set(op, mask) == false)
        return false;
    }
    return {};
  }
  if(e.id() == ID_if)
  {
    const std::optional<bool> t =
      perf_flag_set(to_if_expr(e).true_case(), mask);
    const std::optional<bool> f =
      perf_flag_set(to_if_expr(e).false_case(), mask);
    return t == f ? t : std::optional<bool>{};
  }
  return {};
}

std::optional<perf_capt>
perf_cap_of(const function_contextt &context, const perf_limit_testt &test)
{
  perf_capt cap;
  if(test.limit.is_constant())
    cap.value = numeric_cast<mp_integer>(test.limit);
  else if(test.limit.id() == ID_member)
    cap.field = perf_member_field(test.limit, context.ns);
  else if(test.limit.id() == ID_index)
  {
    cap.field =
      perf_member_field(to_index_expr(test.limit).array(), context.ns);
    cap.index = numeric_cast<mp_integer>(
      skip_typecast(to_index_expr(test.limit).index()));
  }
  if(!cap.value.has_value() && !cap.field.has_value())
    return {};
  cap.text = cap.value.has_value() ? integer2string(*cap.value)
                                   : context.to_string(test.limit);
  cap.function = context.function_id;
  return cap;
}

/// \return the location that \p expr reads (a member or dereference),
///   looking through local copies
static std::optional<exprt>
location_of(const function_contextt &context, const exprt &expr, int depth)
{
  const exprt &e = skip_typecast(expr);
  if(depth > 4)
    return {};
  if(e.id() == ID_member || e.id() == ID_dereference)
    return e;
  if(e.id() == ID_symbol)
  {
    if(
      const auto definition =
        context.single_definition(to_symbol_expr(e).identifier()))
    {
      return location_of(context, (*definition)->assign_rhs(), depth + 1);
    }
  }
  return {};
}

/// \return the collection that goto \p g tests for emptiness (`h == NULL`
///   for the list whose head holder is `h`, or `n == 0` for the size `n`),
///   rooted at a parameter, and the edge on which it is empty
static std::optional<std::pair<perf_patht, goto_programt::const_targett>>
empty_test(const function_contextt &context, goto_programt::const_targett g)
{
  if(g->targets.size() != 1 || g->get_target() == std::next(g))
    return {};
  bool empty_if_true = true;
  const exprt *e = &g->condition();
  while(skip_typecast(*e).id() == ID_not)
  {
    empty_if_true = !empty_if_true;
    e = &to_not_expr(skip_typecast(*e)).op();
  }
  const exprt *tested = nullptr;
  const exprt &c = skip_typecast(*e);
  if(c.id() == ID_equal || c.id() == ID_notequal)
  {
    const exprt &rhs = skip_typecast(to_binary_expr(c).rhs());
    if(
      !rhs.is_zero() &&
      !(rhs.is_constant() && to_constant_expr(rhs).is_null_pointer()))
    {
      return {};
    }
    tested = &to_binary_expr(c).lhs();
    if(c.id() == ID_notequal)
      empty_if_true = !empty_if_true;
  }
  else if(c.type().id() == ID_pointer)
  {
    // `if(p)`: not empty when true.
    tested = &c;
    empty_if_true = !empty_if_true;
  }
  if(tested == nullptr)
    return {};
  const auto location = location_of(context, *tested, 0);
  if(!location.has_value())
    return {};
  const typet &type = location->type();
  if(
    type.id() != ID_pointer && type.id() != ID_signedbv &&
    type.id() != ID_unsignedbv)
  {
    return {};
  }
  auto path = context.lvalue_path(*location);
  if(!path.has_value() || !perf_summary_root(*path))
    return {};
  if(type.id() == ID_pointer)
  {
    path = *path + perf_path_stept{true, {}};
    if(!path.has_value())
      return {};
  }
  return std::make_pair(*path, empty_if_true ? g->get_target() : std::next(g));
}

/// Record in \p facts the comparisons of counters (rooted at parameters)
/// with limits, and the tests of flag parameters, that the growth sites and
/// calls of the function depend on.
static void
find_guards(const function_contextt &context, perf_body_factst &facts)
{
  std::set<unsigned> sites;
  for(const auto &entry : facts.growth_sites)
    sites.insert(entry.second.begin(), entry.second.end());
  for(const auto &call : facts.calls)
    sites.insert(call.instruction->location_number);
  if(sites.empty())
    return;
  const goto_programt &body = context.goto_function.body;
  // Each edge's reachability is computed once, for a bounded number of
  // edges.
  std::map<std::pair<unsigned, unsigned>, std::set<unsigned>> guarded_by;
  const std::size_t max_edges = 256;
  auto guarded =
    [&](
      goto_programt::const_targett g,
      goto_programt::const_targett edge) -> const std::set<unsigned> *
  {
    const auto key = std::make_pair(g->location_number, edge->location_number);
    auto entry = guarded_by.find(key);
    if(entry == guarded_by.end())
    {
      if(guarded_by.size() >= max_edges)
        return nullptr;
      const std::set<unsigned> reachable =
        perf_reachable_without(body, g, edge);
      std::set<unsigned> result;
      for(const auto site : sites)
      {
        if(reachable.count(site) == 0)
          result.insert(site);
      }
      entry = guarded_by.emplace(key, std::move(result)).first;
    }
    return &entry->second;
  };
  forall_goto_program_instructions(g, body)
  {
    if(
      !g->is_goto() || !g->has_condition() || g->targets.size() != 1 ||
      facts.once.count(g->location_number) != 0)
    {
      continue;
    }
    for(const auto &test : perf_limit_tests(context, g))
    {
      const auto counter = context.lvalue_path(test.counter);
      if(!counter.has_value() || !perf_summary_root(*counter))
        continue;
      std::optional<perf_capt> cap = perf_cap_of(context, test);
      if(!cap.has_value())
        continue;
      cap->counter = *counter;
      const std::set<unsigned> *sites_below = guarded(g, test.below);
      if(sites_below == nullptr || sites_below->empty())
        continue;
      facts.guards.push_back({*cap, *sites_below});
    }
    if(const auto empty = empty_test(context, g))
    {
      const std::set<unsigned> *sites_empty = guarded(g, empty->second);
      if(sites_empty != nullptr && !sites_empty->empty())
        facts.empty_guards.emplace_back(empty->first, *sites_empty);
    }
    if(const auto flag = flag_test(context, g->condition()))
    {
      const auto edge = flag->second ? g->get_target() : std::next(g);
      const std::set<unsigned> *sites_set = guarded(g, edge);
      if(sites_set != nullptr && !sites_set->empty())
        facts.flag_guards.push_back({flag->first, *sites_set});
    }
  }
}

namespace
{
/// What a loop of the function searches, for conditional growth: the
/// collections it walks, and what it compares their items with.
struct loop_searcht
{
  std::set<perf_patht> walked;
  perf_value_termst key;
};
} // namespace

static perf_site_grapht site_graph(const function_contextt &context)
{
  perf_site_grapht g;
  const goto_programt &body = context.goto_function.body;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    g.index.emplace(t->location_number, g.instructions.size());
    g.instructions.push_back(t);
  }
  g.successors.resize(g.instructions.size());
  g.predecessors.resize(g.instructions.size());
  for(std::size_t i = 0; i < g.instructions.size(); ++i)
  {
    const auto t = g.instructions[i];
    if(t->is_end_function())
      g.ends.push_back(i);
    if(t->is_function_call() && perf_does_not_return(*t, context.ns))
      continue;
    for(const auto &successor : body.get_successors(t))
    {
      const std::size_t j = g.index.at(successor->location_number);
      g.successors[i].push_back(j);
      g.predecessors[j].push_back(i);
    }
  }
  return g;
}

/// \return the instructions reachable from \p from in \p g (forward, or
///   backward along predecessors), without entering \p avoid; with the
///   number of steps to each
static std::vector<std::size_t> site_reach(
  const perf_site_grapht &g,
  const std::vector<std::size_t> &from,
  bool forward,
  std::optional<std::size_t> avoid)
{
  const std::size_t unreached = std::numeric_limits<std::size_t>::max();
  std::vector<std::size_t> distance(g.instructions.size(), unreached);
  std::vector<std::size_t> work;
  for(const auto i : from)
  {
    if(i != avoid && distance[i] == unreached)
    {
      distance[i] = 0;
      work.push_back(i);
    }
  }
  for(std::size_t next = 0; next < work.size(); ++next)
  {
    const std::size_t i = work[next];
    for(const auto j : forward ? g.successors[i] : g.predecessors[i])
    {
      if(j == avoid || distance[j] != unreached)
        continue;
      distance[j] = distance[i] + 1;
      work.push_back(j);
    }
  }
  return distance;
}

std::vector<std::optional<perf_patht>> perf_argument_objects(
  const function_contextt &context,
  goto_programt::const_targett call)
{
  std::vector<std::optional<perf_patht>> result;
  for(const auto &argument : call->call_arguments())
  {
    if(argument.type().id() == ID_pointer)
      result.push_back(context.value_path(argument, false, call));
    else
      result.emplace_back();
  }
  return result;
}

std::vector<perf_copying_appendt> perf_copying_appends(
  const function_contextt &context,
  goto_programt::const_targett call,
  const std::vector<std::optional<perf_patht>> &object,
  const std::vector<irep_idt> &targets)
{
  std::vector<perf_copying_appendt> result;
  auto add = [&](const perf_patht &target, const irep_idt &callee)
  {
    if(target.root != perf_patht::roott::PARAMETER)
      return;
    for(const auto &r : result)
    {
      if(r.target == target)
        return;
    }
    result.push_back({call, target, callee});
  };
  for(const auto &callee : targets)
  {
    if(const perf_accumulatort *accumulator = context.call_accumulator(callee))
    {
      if(
        accumulator->kind == perf_accumulationt::STRING_APPEND &&
        accumulator->target < object.size() && object[accumulator->target])
      {
        add(*object[accumulator->target], callee);
      }
      continue;
    }
    const function_summaryt *summary = context.body_summary(callee);
    if(summary == nullptr)
      continue;
    for(const auto &fact : summary->accumulations)
    {
      if(
        fact.kind != perf_accumulationt::STRING_APPEND ||
        fact.object.root != perf_patht::roott::PARAMETER ||
        fact.object.parameter >= object.size() ||
        !object[fact.object.parameter])
      {
        continue;
      }
      if(
        const auto lifted =
          perf_substitute(fact.object, *object[fact.object.parameter]))
      {
        add(*lifted, callee);
      }
    }
  }
  return result;
}

/// Add to \p fields the members (field-based) that \p expr reads.
static void read_members(
  const exprt &expr,
  const namespacet &ns,
  std::set<perf_fieldt> &fields)
{
  if(expr.id() == ID_member)
  {
    if(const auto field = perf_member_field(expr, ns))
      fields.insert(*field);
  }
  for(const auto &op : expr.operands())
    read_members(op, ns, fields);
}

/// Add to \p tests the comparisons of a member with a constant in \p expr
/// (`m == c`, `m != c`, looking through typecasts).
static void member_constant_tests(const exprt &expr, std::vector<exprt> &tests)
{
  if(
    (expr.id() == ID_equal || expr.id() == ID_notequal) &&
    expr.operands().size() == 2)
  {
    const exprt &a = skip_typecast(to_binary_expr(expr).op0());
    const exprt &b = skip_typecast(to_binary_expr(expr).op1());
    if(
      (a.id() == ID_member && b.id() == ID_constant) ||
      (b.id() == ID_member && a.id() == ID_constant))
    {
      tests.push_back(expr);
    }
    return;
  }
  for(const auto &op : expr.operands())
    member_constant_tests(op, tests);
}

/// \return a member of \p cache that \p condition compares with a constant
///   such that their equality decides the condition (whatever the other
///   terms: `!(coalesce && ctxt->nodemem != 0)` holds if `nodemem` is 0),
///   with the constant and the value of the condition then
static std::optional<std::tuple<perf_fieldt, mp_integer, bool>> invalid_value(
  const exprt &condition,
  const std::set<perf_fieldt> &cache,
  const namespacet &ns)
{
  std::vector<exprt> tests;
  member_constant_tests(condition, tests);
  for(const auto &test : tests)
  {
    const exprt *m = &skip_typecast(to_binary_expr(test).op0());
    const exprt *c = &skip_typecast(to_binary_expr(test).op1());
    if(m->id() == ID_constant)
      std::swap(m, c);
    const auto field = perf_member_field(*m, ns);
    if(!field.has_value() || cache.count(*field) == 0)
      continue;
    mp_integer value;
    if(c->type().id() == ID_pointer)
    {
      if(!to_constant_expr(*c).is_null_pointer())
        continue;
      value = 0;
    }
    else if(to_integer(to_constant_expr(*c), value))
      continue;
    exprt decided = condition;
    replace_expr(
      test,
      test.id() == ID_equal ? static_cast<exprt>(true_exprt{})
                            : static_cast<exprt>(false_exprt{}),
      decided);
    decided = simplify_expr(decided, ns);
    if(decided.is_true() || decided.is_false())
      return std::make_tuple(*field, value, decided.is_true());
  }
  return {};
}

static std::vector<goto_programt::const_targett> reaching_definitions(
  const perf_site_grapht &g,
  std::size_t at,
  const irep_idt &identifier);

/// \return true if \p t writes into the member \p field of some object:
///   an assignment to (an element of) it, or a copy into it (memcpy and
///   similar functions)
static bool writes_into(
  const function_contextt &context,
  goto_programt::const_targett t,
  const perf_fieldt &field)
{
  std::set<perf_fieldt> read;
  if(t->is_assign())
    read_members(t->assign_lhs(), context.ns, read);
  else if(t->is_function_call() && !t->call_arguments().empty())
  {
    const std::string callee = id2string(perf_callee_name(t->call_function()));
    if(
      callee == "memcpy" || callee == "memmove" || callee == "strcpy" ||
      callee == "strncpy" || callee == "__builtin_memcpy" ||
      callee == "__builtin___memcpy_chk" || callee == "__builtin_memmove" ||
      callee == "__builtin___memmove_chk")
    {
      read_members(t->call_arguments().front(), context.ns, read);
    }
  }
  return read.count(field) != 0;
}

/// Find the appends with a cache of \p facts' function
/// (function_summaryt::cached_appends): a call that appends to a string by
/// copying it, reachable from one edge of a branch and not from the other,
/// where
/// - the branch compares members of another object (the cache) with a
///   constant or with the string's member (`ctxt->nodemem != 0`,
///   `ctxt->lasttext == target->content`);
/// - the other edge writes into the string's member in place (a copy into
///   it, or an assignment to an element);
/// - the function's own code writes a cache member after the copying call
///   (it re-establishes the cache).
static void
find_cached_appends(const function_contextt &context, perf_body_factst &facts)
{
  const perf_fieldt any = perf_fieldt::any();
  if(facts.own_effects.written_fields.count(any) != 0)
    return;
  std::optional<perf_site_grapht> graph;
  const std::size_t unreached = std::numeric_limits<std::size_t>::max();
  for(const auto &call : facts.calls)
  {
    // Arguments that are locals with several definitions, of which one
    // reaches the call (`lastChild = ctxt->node->last` in xmlSAX2Text).
    std::vector<std::optional<perf_patht>> object = call.object;
    const auto &arguments = call.instruction->call_arguments();
    for(std::size_t i = 0; i < object.size() && i < arguments.size(); ++i)
    {
      const exprt &argument = skip_typecast(arguments[i]);
      if(object[i].has_value() || argument.id() != ID_symbol)
        continue;
      if(!graph.has_value())
        graph = site_graph(context);
      const auto definitions = reaching_definitions(
        *graph,
        graph->index.at(call.instruction->location_number),
        to_symbol_expr(argument).identifier());
      if(definitions.size() == 1 && definitions.front()->is_assign())
      {
        object[i] = context.value_path(
          definitions.front()->assign_rhs(), false, definitions.front());
      }
    }
    for(const auto &append :
        perf_copying_appends(context, call.instruction, object, call.targets))
    {
      // The members of the target's path and of its node type are part of
      // the append, not a cache.
      std::set<perf_fieldt> own;
      irep_idt node_tag;
      std::optional<perf_fieldt> text_field;
      for(const auto &step : append.target.steps)
      {
        if(step.field.tag.empty())
          continue;
        own.insert(step.field);
        node_tag = step.field.tag;
        text_field = step.field;
      }
      if(!text_field.has_value())
        continue;
      forall_goto_program_instructions(g, context.goto_function.body)
      {
        if(
          !g->is_goto() || !g->has_condition() || g->targets.size() != 1 ||
          g->get_target() == std::next(g))
        {
          continue;
        }
        std::set<perf_fieldt> read;
        read_members(g->condition(), context.ns, read);
        std::set<perf_fieldt> cache;
        for(const auto &field : read)
        {
          if(
            own.count(field) == 0 && field.tag != node_tag &&
            !field.member.empty() &&
            facts.own_effects.written_fields.count(field) != 0)
          {
            cache.insert(field);
          }
        }
        if(cache.empty())
          continue;
        const auto test = invalid_value(g->condition(), cache, context.ns);
        const bool with_constant = test.has_value();
        if(!with_constant && read.count(*text_field) == 0)
          continue;
        if(!graph.has_value())
          graph = site_graph(context);
        const std::size_t gi = graph->index.at(g->location_number);
        const std::size_t ci =
          graph->index.at(call.instruction->location_number);
        const auto from_target = site_reach(
          *graph,
          {graph->index.at(g->get_target()->location_number)},
          true,
          gi);
        const auto from_next = site_reach(
          *graph, {graph->index.at(std::next(g)->location_number)}, true, gi);
        const bool slow_on_target = from_target[ci] != unreached;
        if(slow_on_target == (from_next[ci] != unreached))
          continue;
        // The other edge appends in place.
        const auto &fast = slow_on_target ? from_next : from_target;
        bool in_place = false;
        for(std::size_t i = 0; i < fast.size() && !in_place; ++i)
        {
          in_place = fast[i] != unreached &&
                     writes_into(context, graph->instructions[i], *text_field);
        }
        if(!in_place)
          continue;
        // The cache is written after the copy.
        const auto after = site_reach(*graph, {ci}, true, std::nullopt);
        bool reestablished = false;
        for(std::size_t i = 0; i < after.size() && !reestablished; ++i)
        {
          const auto t = graph->instructions[i];
          if(after[i] == unreached || i == ci || !t->is_assign())
            continue;
          std::set<perf_fieldt> written;
          if(t->assign_lhs().id() == ID_member)
          {
            if(const auto f = perf_member_field(t->assign_lhs(), context.ns))
              written.insert(*f);
          }
          for(const auto &f : written)
            reestablished |= cache.count(f) != 0;
        }
        if(!reestablished)
          continue;
        perf_cached_appendt fact;
        fact.target = append.target;
        fact.cache = cache;
        fact.function = context.function_id;
        fact.slow = context.to_string(call.instruction->call_function()) +
                    perf_line_of(*call.instruction);
        // On the target edge the condition holds.
        if(with_constant && std::get<2>(*test) == slow_on_target)
        {
          fact.invalid = std::get<1>(*test);
          fact.invalid_field = std::get<0>(*test);
        }
        bool known = false;
        for(const auto &other : facts.own_cached_appends)
          known |= !(other < fact) && !(fact < other);
        if(!known)
          facts.own_cached_appends.push_back(fact);
      }
    }
  }
}

/// Add to \p terms the parameters that the value of \p identifier depends
/// on: a parameter itself, or (through the definitions of a local) the
/// right-hand sides of its assignments and the arguments of the calls that
/// assign it (the result of a call is taken to depend on its arguments
/// only, unless it returns fresh memory); anything else (a global, a local
/// without definitions, too deep) sets `other`.
static void key_terms(
  const function_contextt &context,
  const irep_idt &identifier,
  perf_value_termst &terms,
  std::set<irep_idt> &visiting,
  std::size_t depth)
{
  if(!visiting.insert(identifier).second)
    return;
  if(context.is_global(identifier))
  {
    // Functions and constants named by address are not values.
    const symbolt *symbol = nullptr;
    if(
      context.ns.lookup(identifier, symbol) || !symbol->is_static_lifetime ||
      symbol->type.id() == ID_code)
    {
      return;
    }
    terms.other = true;
    return;
  }
  const auto parameter = context.parameter_index.find(identifier);
  const auto definitions = context.definitions.find(identifier);
  if(parameter != context.parameter_index.end())
  {
    terms.parameters.insert(parameter->second);
    if(definitions == context.definitions.end())
      return;
  }
  else if(
    definitions == context.definitions.end() || depth > 3 ||
    context.is_dirty(identifier))
  {
    terms.other = true;
    return;
  }
  for(const auto &d : definitions->second)
  {
    std::vector<exprt> sources;
    if(d->is_assign())
      sources.push_back(d->assign_rhs());
    else if(d->is_function_call() && fresh_call(context, d))
    {
      // A new object in every call: a different key.
      terms.other = true;
      continue;
    }
    else if(d->is_function_call())
      sources = d->call_arguments();
    else
    {
      terms.other = true;
      continue;
    }
    for(const auto &source : sources)
    {
      for(const auto &symbol : find_symbol_identifiers(source))
        key_terms(context, symbol, terms, visiting, depth + 1);
    }
  }
}

/// \return what \p loop searches: the lists it walks and the sizes it
///   counts to (rooted at parameters or globals), and the key, which is
///   what its conditions and the arguments of its calls read other than
///   its cursors and counter and the locals it assigns (looking through
///   those)
static loop_searcht
loop_search(const function_contextt &context, const natural_loopst::loopt &loop)
{
  loop_searcht result;
  std::set<irep_idt> cursors;
  for(const auto &walk : list_walks(context, loop))
  {
    cursors.insert(walk.cursor.identifier());
    const auto start = walk_start(context, loop, walk.cursor, walk.holder);
    if(start.has_value() && perf_summary_root(*start))
      result.walked.insert(*start);
  }
  if(const auto bound = perf_counted_bound(context, loop))
  {
    cursors.insert(bound->counter);
    for(const auto &b : bound->bounds)
    {
      for(const auto &path : bound_terms(context, b).paths)
      {
        if(perf_summary_root(path))
          result.walked.insert(path);
      }
    }
  }
  if(result.walked.empty())
    return result;
  // The symbols read by the comparisons, through locals assigned in the
  // loop.
  std::set<irep_idt> read;
  for(const auto &t : loop)
  {
    if(t->is_goto() && t->has_condition())
    {
      for(const auto &symbol : find_symbol_identifiers(t->condition()))
        read.insert(symbol);
    }
    else if(t->is_function_call())
    {
      for(const auto &argument : t->call_arguments())
      {
        for(const auto &symbol : find_symbol_identifiers(argument))
          read.insert(symbol);
      }
    }
  }
  std::set<irep_idt> seen;
  std::vector<irep_idt> work{read.begin(), read.end()};
  std::set<irep_idt> outside;
  while(!work.empty())
  {
    const irep_idt identifier = work.back();
    work.pop_back();
    if(cursors.count(identifier) != 0 || !seen.insert(identifier).second)
      continue;
    const auto definitions = context.definitions.find(identifier);
    bool in_loop = false;
    if(definitions != context.definitions.end())
    {
      for(const auto &d : definitions->second)
      {
        if(!loop.contains(d))
          continue;
        in_loop = true;
        std::vector<exprt> sources;
        if(d->is_assign())
          sources.push_back(d->assign_rhs());
        else if(d->is_function_call())
          sources = d->call_arguments();
        for(const auto &source : sources)
        {
          for(const auto &symbol : find_symbol_identifiers(source))
            work.push_back(symbol);
        }
      }
    }
    if(!in_loop)
      outside.insert(identifier);
  }
  // The parameters that the walked collections are rooted at are the
  // collection, not the key.
  std::set<irep_idt> roots;
  for(const auto &path : result.walked)
  {
    for(const auto &parameter : context.parameter_index)
    {
      if(
        path.root == perf_patht::roott::PARAMETER &&
        parameter.second == path.parameter)
      {
        roots.insert(parameter.first);
      }
    }
  }
  std::set<irep_idt> visiting;
  bool any = false;
  for(const auto &identifier : outside)
  {
    if(roots.count(identifier) != 0)
      continue;
    key_terms(context, identifier, result.key, visiting, 0);
    any = true;
  }
  // Nothing but the collection and constants: not known what is compared.
  if(!any)
    result.key.other = true;
  return result;
}

/// \return the condition of goto \p g on its edge to its target (if
///   \p to_target) or to the next instruction, as text
static std::string guard_text(
  const function_contextt &context,
  goto_programt::const_targett g,
  bool to_target)
{
  const exprt &condition = g->condition();
  return "`" +
         context.to_string(simplify_expr(
           to_target ? condition : boolean_negate(condition), context.ns)) +
         "`";
}

/// \return where goto \p g is, as text: the function and line
static std::string
guard_where(const function_contextt &context, goto_programt::const_targett g)
{
  std::string text = " in " + id2string(context.function_id);
  const irep_idt &line = g->source_location().get_line();
  if(!line.empty())
    text += " (line " + id2string(line) + ")";
  return text;
}

/// \return the assignments and calls that assign \p identifier as a whole
///   and reach instruction \p at of \p g (index), without another such
///   definition in between
static std::vector<goto_programt::const_targett> reaching_definitions(
  const perf_site_grapht &g,
  std::size_t at,
  const irep_idt &identifier)
{
  auto defines = [&identifier](goto_programt::const_targett t)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    return lhs != nullptr && lhs->id() == ID_symbol &&
           to_symbol_expr(*lhs).identifier() == identifier;
  };
  std::vector<goto_programt::const_targett> result;
  std::vector<bool> seen(g.instructions.size(), false);
  std::vector<std::size_t> work{g.predecessors[at]};
  while(!work.empty())
  {
    const std::size_t i = work.back();
    work.pop_back();
    if(seen[i])
      continue;
    seen[i] = true;
    if(defines(g.instructions[i]))
    {
      result.push_back(g.instructions[i]);
      continue;
    }
    work.insert(work.end(), g.predecessors[i].begin(), g.predecessors[i].end());
  }
  return result;
}

bool perf_unavoidable(
  const perf_body_factst &facts,
  const std::set<unsigned> &locations)
{
  const perf_site_grapht &g = facts.site_graph;
  if(g.instructions.empty())
    return false;
  std::vector<bool> avoid(g.instructions.size(), false);
  for(const auto location : locations)
  {
    const auto entry = g.index.find(location);
    if(entry != g.index.end())
      avoid[entry->second] = true;
  }
  if(avoid[0])
    return true;
  std::vector<bool> seen(g.instructions.size(), false);
  std::vector<std::size_t> work{0};
  seen[0] = true;
  while(!work.empty())
  {
    const std::size_t i = work.back();
    work.pop_back();
    if(g.instructions[i]->is_end_function())
      return false;
    for(const auto j : g.successors[i])
    {
      if(!avoid[j] && !seen[j])
      {
        seen[j] = true;
        work.push_back(j);
      }
    }
  }
  return true;
}

bool perf_not_found_test(const exprt &condition, const irep_idt &identifier)
{
  const exprt &c = skip_typecast(condition);
  auto is = [&identifier](const exprt &e)
  {
    const exprt &x = skip_typecast(e);
    return x.id() == ID_symbol && to_symbol_expr(x).identifier() == identifier;
  };
  auto value = [](const exprt &e) -> std::optional<mp_integer>
  {
    const exprt &x = skip_typecast(e);
    if(x.is_constant() && to_constant_expr(x).is_null_pointer())
      return mp_integer{0};
    return numeric_cast<mp_integer>(x);
  };
  if(c.id() == ID_not)
    return is(to_not_expr(c).op());
  if(c.operands().size() != 2)
    return false;
  const exprt &lhs = to_binary_expr(c).op0();
  const exprt &rhs = to_binary_expr(c).op1();
  const bool left = is(lhs);
  if(!left && !is(rhs))
    return false;
  const std::optional<mp_integer> v = value(left ? rhs : lhs);
  if(!v.has_value())
    return false;
  if(c.id() == ID_equal)
    return *v == 0 || *v == -1;
  // `x < 0`, `x <= -1` (and `0 > x`, `-1 >= x`)
  if((c.id() == ID_lt && left) || (c.id() == ID_gt && !left))
    return *v <= 0;
  if((c.id() == ID_le && left) || (c.id() == ID_ge && !left))
    return *v <= -1;
  return false;
}

/// \return true if \p condition compares a pointer parameter (that the
///   function does not assign) with NULL, or tests it alone (`if(p)`)
static bool
null_parameter_test(const function_contextt &context, const exprt &condition)
{
  const exprt *e = &skip_typecast(condition);
  while(e->id() == ID_not)
    e = &skip_typecast(to_not_expr(*e).op());
  if(e->id() == ID_equal || e->id() == ID_notequal)
  {
    const exprt &lhs = skip_typecast(to_binary_expr(*e).lhs());
    const exprt &rhs = skip_typecast(to_binary_expr(*e).rhs());
    auto zero = [](const exprt &x)
    {
      return x.is_zero() ||
             (x.is_constant() && to_constant_expr(x).is_null_pointer());
    };
    if(zero(rhs))
      e = &lhs;
    else if(zero(lhs))
      e = &rhs;
    else
      return false;
  }
  if(e->id() != ID_symbol || e->type().id() != ID_pointer)
    return false;
  const irep_idt &identifier = to_symbol_expr(*e).identifier();
  return context.parameter_index.count(identifier) != 0 &&
         context.definitions.count(identifier) == 0;
}

/// Record in \p facts when the growth sites, append sites and the calls
/// that may grow a collection run (perf_site_conditiont), and the key terms
/// of the arguments of all calls.
static void
find_site_conditions(const function_contextt &context, perf_body_factst &facts)
{
  std::set<unsigned> sites;
  for(const auto &entry : facts.growth_sites)
    sites.insert(entry.second.begin(), entry.second.end());
  for(const auto &entry : facts.append_sites)
    sites.insert(entry.second.begin(), entry.second.end());
  std::map<unsigned, std::size_t> call_index;
  for(std::size_t c = 0; c < facts.calls.size(); ++c)
  {
    perf_call_sitet &call = facts.calls[c];
    call_index.emplace(call.instruction->location_number, c);
    for(const auto &argument : call.instruction->call_arguments())
    {
      perf_value_termst terms;
      std::set<irep_idt> visiting;
      for(const auto &symbol : find_symbol_identifiers(argument))
        key_terms(context, symbol, terms, visiting, 0);
      call.key_terms.push_back(std::move(terms));
    }
    if(call.once)
      continue;
    // Calls whose callees may grow something (or whose summaries are not
    // complete yet: functions of the same component).
    for(const auto &target : call.targets)
    {
      const function_summaryt *summary = context.body_summary(target);
      if(
        summary != nullptr &&
        (!summary->grown_fields.empty() || !summary->grown_lists.empty() ||
         !summary->steps.empty() || target == context.function_id))
      {
        sites.insert(call.instruction->location_number);
        break;
      }
    }
  }
  if(sites.empty())
    return;
  facts.site_graph = site_graph(context);
  const perf_site_grapht &graph = facts.site_graph;
  if(graph.instructions.empty())
    return;
  natural_loopst loops;
  loops(context.goto_function.body);
  std::map<unsigned, loop_searcht> searches;
  auto search_of = [&](const natural_loopst::loop_mapt::value_type &loop)
    -> const loop_searcht &
  {
    auto entry = searches.find(loop.first->location_number);
    if(entry == searches.end())
    {
      entry =
        searches
          .emplace(
            loop.first->location_number, loop_search(context, loop.second))
          .first;
    }
    return entry->second;
  };
  const std::size_t max_guards = 8;
  const std::vector<std::size_t> reached =
    site_reach(graph, {0}, true, std::nullopt);
  for(const auto location : sites)
  {
    const auto at = graph.index.find(location);
    if(at == graph.index.end())
      continue;
    const std::size_t l = at->second;
    perf_site_conditiont &condition = facts.site_conditions[location];
    // Unavoidable: no return is reachable from the entry without it.
    const std::vector<std::size_t> avoiding = site_reach(graph, {0}, true, l);
    condition.unavoidable = true;
    for(const auto end : graph.ends)
    {
      if(avoiding[end] != std::numeric_limits<std::size_t>::max())
        condition.unavoidable = false;
    }
    if(condition.unavoidable)
      continue;
    // The branches with an edge from which the site cannot be reached,
    // and one from which it can, closest first.
    const std::vector<std::size_t> to_site =
      site_reach(graph, {l}, false, std::nullopt);
    auto reaches = [&](std::size_t i)
    { return to_site[i] != std::numeric_limits<std::size_t>::max(); };
    std::vector<std::pair<std::size_t, std::size_t>> branches;
    for(std::size_t i = 0; i < graph.instructions.size(); ++i)
    {
      const auto g = graph.instructions[i];
      if(
        i == l || !reaches(i) ||
        reached[i] == std::numeric_limits<std::size_t>::max() ||
        !g->is_goto() || !g->has_condition() || g->condition().is_true() ||
        g->targets.size() != 1)
      {
        continue;
      }
      const std::size_t target =
        graph.index.at(g->get_target()->location_number);
      const std::size_t next = graph.index.at(std::next(g)->location_number);
      if(reaches(target) != reaches(next))
        branches.emplace_back(to_site[i], i);
    }
    std::sort(branches.begin(), branches.end());
    for(const auto &branch : branches)
    {
      if(condition.guards.size() >= max_guards)
        break;
      const auto g = graph.instructions[branch.second];
      const bool to_target =
        reaches(graph.index.at(g->get_target()->location_number));
      perf_site_conditiont::guardt guard;
      guard.text = guard_text(context, g, to_target);
      guard.where = guard_where(context, g);
      // The condition on the edge towards the site.
      const exprt on_edge = simplify_expr(
        to_target ? g->condition() : boolean_negate(g->condition()),
        context.ns);
      // An exit of a loop that walks a collection (a match found), with the
      // site on the edge that continues the walk: the site runs if no item
      // matches.
      for(const auto &loop : loops.loop_map)
      {
        if(
          !loop.second.contains(g) ||
          (loop.second.contains(g->get_target()) &&
           loop.second.contains(std::next(g))) ||
          !loop.second.contains(to_target ? g->get_target() : std::next(g)))
        {
          continue;
        }
        const loop_searcht &search = search_of(loop);
        if(search.walked.empty())
          continue;
        guard.kind = perf_site_conditiont::guardt::kindt::SEARCH;
        guard.searched.insert(search.walked.begin(), search.walked.end());
        guard.key_parameters.insert(
          search.key.parameters.begin(), search.key.parameters.end());
        guard.key_other |= search.key.other;
      }
      // A test of a local that a search loop assigns (the cursor, or a
      // "found" flag), or of the result of calls.
      const auto symbols = find_symbol_identifiers(g->condition());
      for(const auto &identifier : symbols)
      {
        if(
          guard.kind != perf_site_conditiont::guardt::kindt::OTHER ||
          context.is_global(identifier) ||
          context.parameter_index.count(identifier) != 0 ||
          context.definitions.count(identifier) == 0)
        {
          continue;
        }
        // The edge on which nothing was found (NULL, 0, negative).
        const bool not_found = perf_not_found_test(on_edge, identifier);
        guard.not_found |= not_found;
        const std::vector<goto_programt::const_targett> reaching =
          reaching_definitions(graph, branch.second, identifier);
        for(const auto &d : reaching)
        {
          if(!not_found)
            break;
          for(const auto &loop : loops.loop_map)
          {
            if(!loop.second.contains(d))
              continue;
            const loop_searcht &search = search_of(loop);
            if(search.walked.empty())
              continue;
            guard.kind = perf_site_conditiont::guardt::kindt::SEARCH;
            guard.searched.insert(search.walked.begin(), search.walked.end());
            guard.key_parameters.insert(
              search.key.parameters.begin(), search.key.parameters.end());
            guard.key_other |= search.key.other;
          }
        }
        if(guard.kind != perf_site_conditiont::guardt::kindt::OTHER)
          break;
        // Calls that assign it (the definitions that reach the branch),
        // also through one local copy (goto-cc's `return_value_f = f(x);
        // n = return_value_f;`).
        for(const auto &d : reaching)
        {
          std::vector<goto_programt::const_targett> sources{d};
          if(d->is_assign())
          {
            const exprt &rhs = skip_typecast(d->assign_rhs());
            const auto copied =
              rhs.id() == ID_symbol
                ? context.definitions.find(to_symbol_expr(rhs).identifier())
                : context.definitions.end();
            if(copied != context.definitions.end())
              sources = copied->second;
          }
          for(const auto &source : sources)
          {
            const auto c = call_index.find(source->location_number);
            if(source->is_function_call() && c != call_index.end())
              guard.calls.push_back(c->second);
          }
        }
      }
      if(
        guard.kind == perf_site_conditiont::guardt::kindt::OTHER &&
        !guard.calls.empty())
      {
        guard.kind = perf_site_conditiont::guardt::kindt::RESULT;
      }
      else if(guard.kind == perf_site_conditiont::guardt::kindt::OTHER)
      {
        if(const auto empty = empty_test(context, g))
        {
          // On the edge on which it is empty: the first item; on the
          // other edge, the growth of a list that has items.
          guard.kind =
            empty->second == (to_target ? g->get_target() : std::next(g))
              ? perf_site_conditiont::guardt::kindt::EMPTY
              : perf_site_conditiont::guardt::kindt::NOT_EMPTY;
          guard.searched.insert(empty->first);
        }
        else if(null_parameter_test(context, g->condition()))
          guard.kind = perf_site_conditiont::guardt::kindt::NULL_PARAMETER;
      }
      condition.guards.push_back(std::move(guard));
    }
  }
}

/// Record in \p facts if the function returns a capacity that grows
/// geometrically from one integer parameter (or constants, or other
/// parameters).
static void
find_returns_scaled(const function_contextt &context, perf_body_factst &facts)
{
  std::optional<std::size_t> scaled;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(!t->is_set_return_value())
      continue;
    const exprt &value = t->return_value();
    if(value.type().id() != ID_signedbv && value.type().id() != ID_unsignedbv)
      return;
    const exprt expanded = skip_typecast(expand(context, value, 0));
    const perf_value_termst terms = depends(context, value);
    if(expanded.is_constant() || expanded.id() == ID_unary_minus)
      continue;
    if(!terms.paths.empty() || terms.other)
      return;
    if(!perf_scales_variable(expanded))
    {
      // A parameter itself (a minimum or maximum): fine.
      if(expanded.id() == ID_symbol && terms.parameters.size() == 1)
        continue;
      return;
    }
    if(
      terms.parameters.size() != 1 ||
      (scaled.has_value() && *scaled != *terms.parameters.begin()))
    {
      return;
    }
    scaled = *terms.parameters.begin();
  }
  facts.returns_scaled = scaled;
}

/// \return true if every path from \p from to the end of the function of
///   \p body passes through \p through (paths that do not return, such as
///   a panic's `assume(false)`, do not count)
static bool always_reaches(
  const goto_programt &body,
  goto_programt::const_targett from,
  goto_programt::const_targett through)
{
  std::set<unsigned> seen{from->location_number};
  std::vector<goto_programt::const_targett> work{from};
  while(!work.empty())
  {
    const auto t = work.back();
    work.pop_back();
    if(t == through)
      continue;
    if(t->is_end_function())
      return false;
    if(t->is_assume() && t->condition().is_false())
      continue;
    for(const auto &s : body.get_successors(t))
    {
      if(seen.insert(s->location_number).second)
        work.push_back(s);
    }
  }
  return true;
}

/// Record in the calls of \p facts the arguments that are the amount by
/// which the function grows a size to a new value
/// (perf_call_sitet::growth_arguments).
static void
find_growth_arguments(const function_contextt &context, perf_body_factst &facts)
{
  const goto_programt &body = context.goto_function.body;
  for(auto &call : facts.calls)
  {
    const auto &arguments = call.instruction->call_arguments();
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      if(
        arguments[i].type().id() != ID_unsignedbv &&
        arguments[i].type().id() != ID_signedbv)
      {
        continue;
      }
      const exprt amount = skip_typecast(expand(context, arguments[i], 0));
      if(amount.id() != ID_minus || amount.operands().size() != 2)
        continue;
      const exprt &target = skip_typecast(to_minus_expr(amount).op0());
      const auto size =
        context.lvalue_path(skip_typecast(to_minus_expr(amount).op1()));
      if(!size.has_value() || target.is_constant())
        continue;
      forall_goto_program_instructions(t, body)
      {
        if(
          t->is_assign() && context.lvalue_path(t->assign_lhs()) == size &&
          skip_typecast(expand(context, t->assign_rhs(), 0)) == target &&
          always_reaches(body, call.instruction, t))
        {
          call.growth_arguments.insert(i);
          break;
        }
      }
    }
  }
}

perf_body_factst perf_body_facts(const function_contextt &context)
{
  perf_body_factst facts;
  facts.once = perf_once_region(context, false);
  std::vector<goto_programt::const_targett> conditions;
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    own_effects(context, t, facts);
    if(t->is_assign())
      find_growth(context, t, facts);
    if(
      t->is_goto() && t->has_condition() &&
      facts.once.count(t->location_number) == 0)
    {
      find_bounds(context, t, facts);
      conditions.push_back(t);
    }
    if(!t->is_function_call())
      continue;
    if(t->call_lhs().is_not_nil())
      facts.own_effects.join(context.lhs_effect(t, t->call_lhs()));
    facts.calls.push_back(make_call_site(context, t));
    facts.calls.back().once = facts.once.count(t->location_number) != 0;
    if(facts.calls.back().targets.empty())
    {
      facts.own_effects.unknown = true;
      facts.own_cost.cost_class = perf_costt::classt::UNKNOWN;
    }
    find_accumulating_call(context, facts.calls.size() - 1, facts);
  }
  for(const auto &undo : facts.undo_sites)
  {
    for(const auto &condition : conditions)
    {
      if(reads_path_anywhere(context, condition->condition(), undo.first))
      {
        facts.tested_undo_fields.insert(undo.first);
        break;
      }
    }
  }
  find_growth_arguments(context, facts);
  // The capacities that callees grow geometrically: a resize called when
  // the size reaches the capacity (`if len == cap { grow_to(len + 1) }`).
  for(const auto &call : facts.calls)
  {
    const function_summaryt *callee = context.body_summary(call.callee);
    if(callee == nullptr)
      continue;
    for(const auto &path : callee->scaled_fields)
    {
      if(
        path.root != perf_patht::roott::PARAMETER ||
        path.parameter >= call.object.size() || !call.object[path.parameter])
      {
        continue;
      }
      if(
        const auto lifted = perf_substitute(path, *call.object[path.parameter]))
      {
        facts.scaled_fields.insert(*lifted);
      }
    }
  }
  // After all growth facts are known (capacity_guarded).
  for(auto &call : facts.calls)
  {
    call.amortised = capacity_guarded(context, facts, call.instruction, {});
    if(call.once)
      continue;
    // The paths that the call adds to own_cost.paths are walked at the
    // call (walk_sites).
    std::set<perf_patht> earlier;
    earlier.swap(facts.own_cost.paths);
    library_call_cost(context, call, facts);
    for(const auto &path : facts.own_cost.paths)
      facts.walk_sites[path].insert(call.instruction->location_number);
    facts.own_cost.paths.insert(earlier.begin(), earlier.end());
  }
  find_own_loops(context, facts);
  find_return_sources(context, facts);
  find_appends_after_last(context, facts);
  find_list_insertions(context, facts);
  find_returns_load(context, facts);
  find_restored_fields(context, facts);
  find_guards(context, facts);
  find_site_conditions(context, facts);
  find_returns_scaled(context, facts);
  find_cached_appends(context, facts);
  facts.own_tail_walks = perf_own_tail_walks(context);
  return facts;
}
