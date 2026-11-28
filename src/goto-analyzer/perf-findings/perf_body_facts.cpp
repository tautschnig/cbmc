/*******************************************************************\

Module: Performance findings: facts about function bodies

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: facts about function bodies

#include "perf_body_facts.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>

#include <analyses/natural_loops.h>

#include "perf_function_context.h"
#include "perf_util.h"

#include <functional>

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
        return;
      }
      if(value.has_value() && *value <= -1)
      {
        facts.shrunk_fields.insert(*path);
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
        facts.bounded_fields.insert(*path);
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

/// Record in \p implied the flags (by flag_key) whose value \p condition
/// fixes when it has the value \p polarity: true if the flag is non-zero.
static void implied_flags(
  const exprt &condition,
  bool polarity,
  const std::function<std::optional<std::string>(const exprt &)> &flag_key,
  std::map<std::string, bool> &implied)
{
  const exprt &c = skip_typecast(condition);
  if(c.id() == ID_not)
  {
    implied_flags(to_not_expr(c).op(), !polarity, flag_key, implied);
    return;
  }
  if((c.id() == ID_and && polarity) || (c.id() == ID_or && !polarity))
  {
    for(const auto &op : c.operands())
      implied_flags(op, polarity, flag_key, implied);
    return;
  }
  if(
    (c.id() == ID_notequal || c.id() == ID_equal) &&
    skip_typecast(to_binary_expr(c).rhs()).is_zero())
  {
    if(const auto key = flag_key(to_binary_expr(c).lhs()))
      implied.emplace(*key, (c.id() == ID_notequal) == polarity);
    return;
  }
  if(c.type().id() == ID_bool && c.id() != ID_symbol)
    return;
  if(const auto key = flag_key(c))
    implied.emplace(*key, polarity);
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
    const auto value = numeric_cast<mp_integer>(skip_typecast(t->assign_rhs()));
    if(!value.has_value() || *value == 0)
      continue;
    if(const auto key = flag_key(t->assign_lhs()))
      flags[*key].push_back(t);
  }
  std::set<unsigned> result;
  if(flags.empty())
    return result;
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
      implied_flags(t->condition(), jump, flag_key, implied);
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
        bool sets_flag = false;
        for(const auto &assignment : set->second)
          sets_flag |= region.count(assignment->location_number) != 0;
        if(sets_flag)
          result.insert(region.begin(), region.end());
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

/// \return the list walks `q = q->f` in \p loop: the cursor and the link
static std::vector<std::pair<symbol_exprt, perf_fieldt>>
list_walks(const function_contextt &context, const natural_loopst::loopt &loop)
{
  std::vector<std::pair<symbol_exprt, perf_fieldt>> result;
  for(const auto &t : loop)
  {
    if(!t->is_assign() || t->assign_lhs().id() != ID_symbol)
      continue;
    const symbol_exprt &q = to_symbol_expr(t->assign_lhs());
    const exprt &rhs = skip_typecast(t->assign_rhs());
    if(
      q.type().id() != ID_pointer || rhs.id() != ID_member ||
      to_member_expr(rhs).struct_op().id() != ID_dereference ||
      skip_typecast(
        to_dereference_expr(to_member_expr(rhs).struct_op()).pointer()) != q)
    {
      continue;
    }
    if(const auto link = perf_member_field(rhs, context.ns))
      result.emplace_back(q, *link);
  }
  return result;
}

/// \return the object that cursor \p q of \p loop starts at: the path of
///   the value of its only assignment outside the loop
static std::optional<perf_patht> walk_start(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  const symbol_exprt &q)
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
      if(start.has_value() || !t->is_assign())
        return {};
      start = t;
    }
  }
  if(!start.has_value())
  {
    if(parameter == context.parameter_index.end())
      return {};
    perf_patht result;
    result.parameter = parameter->second;
    return result;
  }
  return context.value_path((*start)->assign_rhs());
}

/// \return true if, outside \p loop, the function writes member \p link
///   through cursor \p q (appends after the last element)
static bool links_after(
  const function_contextt &context,
  const natural_loopst::loopt &loop,
  const symbol_exprt &q,
  const perf_fieldt &link)
{
  forall_goto_program_instructions(t, context.goto_function.body)
  {
    if(loop.contains(t) || !t->is_assign())
      continue;
    const exprt &lhs = t->assign_lhs();
    if(
      lhs.id() == ID_member &&
      to_member_expr(lhs).struct_op().id() == ID_dereference &&
      skip_typecast(
        to_dereference_expr(to_member_expr(lhs).struct_op()).pointer()) == q &&
      perf_member_field(lhs, context.ns) == link)
    {
      return true;
    }
  }
  return false;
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
    const auto start = walk_start(context, loop, walk.first);
    if(!start.has_value() || start->root != perf_patht::roott::PARAMETER)
      continue;
    found = true;
    facts.cursors.emplace(
      walk.first.identifier(), std::make_pair(*start, walk.second));
    facts.own_cost.paths.insert(*start);
    if(links_after(context, loop, walk.first, walk.second))
    {
      perf_accumulation_factt append;
      append.kind = perf_accumulationt::LIST_APPEND;
      append.object = *start;
      append.link = walk.second;
      facts.own_accumulations.push_back(append);
    }
    if(start->steps.empty())
    {
      walked.insert(start->parameter);
      continue;
    }
    perf_traversed_argumentt argument{start->parameter, {}, true};
    argument.path = start->steps;
    argument.link = walk.second;
    loop_reads(context, loop, argument);
    facts.own_traversal.arguments.push_back(argument);
    facts.own_traversal.list = true;
  }
  return found;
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
          const auto start = walk_start(context, loop, walk.first);
          if(
            start.has_value() && start->steps.empty() &&
            start->parameter == index)
          {
            argument.link = walk.second;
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
    if(!walks && traversed.empty())
      facts.own_cost.cost_class = perf_costt::classt::UNKNOWN;
  }
  dest.comparison = comparison_scan && !single_scan;
}

/// Record the effects of instruction \p t that are not calls.
static void own_effects(
  const function_contextt &context,
  goto_programt::const_targett t,
  perf_body_factst &facts)
{
  if(t->is_assign())
    facts.own_effects.join(context.lhs_effect(t, t->assign_lhs()));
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
      call.value.push_back(depends(context, argument));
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
    if(*length < arguments.size())
    {
      // Only the fields the length grows with: `n - pos` does not grow with
      // pos, and `alloc - head % alloc` not with head.
      const perf_value_termst terms =
        depends(context, arguments[*length], true);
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

/// Collect where returned pointers come from.
static void
find_return_sources(const function_contextt &context, perf_body_factst &facts)
{
  using sourcet = perf_return_sourcet;
  std::set<irep_idt> visiting;
  std::function<void(const exprt &, std::size_t)> sources =
    [&](const exprt &value_full, std::size_t depth)
  {
    const exprt &value = skip_typecast(value_full);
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

perf_body_factst perf_body_facts(const function_contextt &context)
{
  perf_body_factst facts;
  facts.once = perf_once_region(context, false);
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
    if(!facts.calls.back().once)
      library_call_cost(context, facts.calls.back(), facts);
    find_accumulating_call(context, facts.calls.size() - 1, facts);
  }
  find_own_loops(context, facts);
  find_return_sources(context, facts);
  find_appends_after_last(context, facts);
  return facts;
}
