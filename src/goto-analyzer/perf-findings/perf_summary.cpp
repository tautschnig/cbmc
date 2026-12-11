/*******************************************************************\

Module: Performance findings: function summaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: function summaries
///
/// For each function with a body, perf_body_facts collects what the
/// function does itself (writes, loops, calls with their arguments as access
/// paths). Then, bottom-up over the strongly connected components of the
/// call graph, summarise() combines these facts with the summaries of the
/// callees, substituting the callers' arguments for the callees'
/// parameters.

#include "perf_summary.h"

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/expr_util.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>

#include <goto-programs/goto_functions.h>

#include "perf_body_facts.h"
#include "perf_function_context.h"
#include "perf_tail.h"
#include "perf_util.h"

#include <algorithm>
#include <tuple>
#include <unordered_set>

/// The suffix of the names under which libxml2 and libxslt define their
/// exported functions.
static const char *const internal_alias_suffix = "__internal_alias";
/// fontconfig and GTK 2 define their functions as `IA__name` and export
/// `name` as an alias (fcalias.h, gtkalias.h).
static const char *const internal_alias_prefix = "IA__";

std::size_t perf_alias_cells(const goto_functiont &goto_function)
{
  std::unordered_set<irep_idt> objects;
  for(const auto &instruction : goto_function.body.instructions)
  {
    instruction.apply(
      [&objects](const exprt &expr)
      {
        expr.visit_pre(
          [&objects](const exprt &e)
          {
            if(e.id() == ID_symbol && e.type().id() == ID_pointer)
              objects.insert(to_symbol_expr(e).identifier());
            else if(e.id() == ID_address_of)
            {
              const exprt &root = object_descriptor_exprt::root_object(
                to_address_of_expr(e).object());
              if(root.id() == ID_symbol)
                objects.insert(to_symbol_expr(root).identifier());
            }
          });
      });
  }
  // (the unknown, null and dynamic objects)
  return goto_function.body.instructions.size() * (objects.size() + 3);
}

std::size_t perf_dominator_cells(const goto_functiont &goto_function)
{
  // The immediate dominators by the iterative algorithm of Cooper, Harvey
  // and Kennedy ("A Simple, Fast Dominance Algorithm"), on the instructions
  // in reverse postorder; the result is the sum of the depths in the
  // dominator tree, which is the number of entries of the dominator sets
  // that cfg_dominators_templatet stores.
  const goto_programt &body = goto_function.body;
  std::vector<goto_programt::const_targett> instructions;
  std::unordered_map<unsigned, std::size_t> index;
  forall_goto_program_instructions(t, body)
  {
    index.emplace(t->location_number, instructions.size());
    instructions.push_back(t);
  }
  const std::size_t n = instructions.size();
  if(n == 0)
    return 0;
  std::vector<std::vector<std::size_t>> successors(n), predecessors(n);
  for(std::size_t i = 0; i < n; ++i)
  {
    for(const auto &successor : body.get_successors(instructions[i]))
    {
      const std::size_t j = index.at(successor->location_number);
      successors[i].push_back(j);
      predecessors[j].push_back(i);
    }
  }
  // reverse postorder from the entry, iteratively
  const std::size_t none = n;
  std::vector<std::size_t> order(n, none), postorder;
  std::vector<std::size_t> next(n, 0);
  std::vector<bool> visited(n, false);
  std::vector<std::size_t> stack{0};
  visited[0] = true;
  while(!stack.empty())
  {
    const std::size_t i = stack.back();
    if(next[i] < successors[i].size())
    {
      const std::size_t j = successors[i][next[i]++];
      if(!visited[j])
      {
        visited[j] = true;
        stack.push_back(j);
      }
      continue;
    }
    stack.pop_back();
    order[i] = postorder.size();
    postorder.push_back(i);
  }
  std::vector<std::size_t> idom(n, none);
  idom[0] = 0;
  auto intersect = [&](std::size_t a, std::size_t b)
  {
    while(a != b)
    {
      while(order[a] < order[b])
        a = idom[a];
      while(order[b] < order[a])
        b = idom[b];
    }
    return a;
  };
  for(bool changed = true; changed;)
  {
    changed = false;
    for(auto it = postorder.rbegin(); it != postorder.rend(); ++it)
    {
      const std::size_t i = *it;
      if(i == 0)
        continue;
      std::size_t dominator = none;
      for(const std::size_t p : predecessors[i])
      {
        if(idom[p] == none)
          continue;
        dominator = dominator == none ? p : intersect(p, dominator);
      }
      if(dominator != none && idom[i] != dominator)
      {
        idom[i] = dominator;
        changed = true;
      }
    }
  }
  // depths, in reverse postorder (a dominator comes before what it
  // dominates)
  std::vector<std::size_t> depth(n, 0);
  std::size_t cells = 0;
  for(auto it = postorder.rbegin(); it != postorder.rend(); ++it)
  {
    const std::size_t i = *it;
    depth[i] = i == 0 ? 1 : depth[idom[i]] + 1;
    cells += depth[i];
  }
  return cells;
}

bool perf_analysed(const goto_functiont &goto_function)
{
  if(!goto_function.body_available())
    return false;
  const std::size_t size = goto_function.body.instructions.size();
  if(size <= perf_max_function_instructions)
    return true;
  return size <= perf_max_large_function_instructions &&
         perf_alias_cells(goto_function) <= perf_max_alias_cells &&
         perf_dominator_cells(goto_function) <= perf_max_dominator_cells;
}

std::string as_string(perf_costt::classt cost_class)
{
  switch(cost_class)
  {
  case perf_costt::classt::CONSTANT:
    return "constant";
  case perf_costt::classt::LINEAR:
    return "linear";
  case perf_costt::classt::UNKNOWN:
    return "unknown";
  }
  UNREACHABLE;
}

void perf_costt::add(const perf_costt &other)
{
  if(cost_class == classt::UNKNOWN || other.cost_class == classt::UNKNOWN)
  {
    cost_class = classt::UNKNOWN;
  }
  else if(other.cost_class == classt::LINEAR)
    cost_class = classt::LINEAR;
  paths.insert(other.paths.begin(), other.paths.end());
  parameters.insert(other.parameters.begin(), other.parameters.end());
}

bool perf_accumulation_factt::operator<(
  const perf_accumulation_factt &other) const
{
  if(kind != other.kind)
    return kind < other.kind;
  if(!(object == other.object))
    return object < other.object;
  if(!(link == other.link))
    return link < other.link;
  return counter < other.counter;
}

bool perf_cached_appendt::operator<(const perf_cached_appendt &other) const
{
  return std::tie(target, cache, invalid, invalid_field, function, slow) <
         std::tie(
           other.target,
           other.cache,
           other.invalid,
           other.invalid_field,
           other.function,
           other.slow);
}

bool perf_capt::operator<(const perf_capt &other) const
{
  return std::tie(counter, value, field, index) <
         std::tie(other.counter, other.value, other.field, other.index);
}

std::string perf_fingerprint(
  const irep_idt &function_id,
  const goto_functiont &goto_function)
{
  const auto &instructions = goto_function.body.instructions;
  std::string result = std::to_string(instructions.size());
  if(!instructions.empty())
  {
    const source_locationt &location = instructions.front().source_location();
    result = id2string(location.get_file()) + ":" +
             id2string(location.get_line()) + ":" + result;
  }
  // The number of each kind of instruction, as a cheap hash of the body.
  std::size_t hash = 0;
  for(const auto &instruction : instructions)
    hash = hash * 31 + static_cast<std::size_t>(instruction.type());
  return result + ":" + std::to_string(hash % 1000000007);
}

namespace
{
/// Combines the facts of a body with the summaries of its callees.
class summarisert
{
public:
  summarisert(
    const goto_functionst &goto_functions,
    const namespacet &ns,
    const perf_type_factst &type_facts,
    summariest &summaries)
    : goto_functions{goto_functions},
      ns{ns},
      type_facts{type_facts},
      summaries{summaries}
  {
  }

  /// Compute the summary of \p function from \p facts and the current
  /// summaries of its callees.
  /// \return true if the effects changed
  bool summarise(const irep_idt &function, const perf_body_factst &facts);

  /// The strongly connected component being summarised. Facts of callees
  /// in it are only used if the argument is a parameter itself: otherwise
  /// the paths of recursive calls grow with each round.
  std::set<irep_idt> component;

  /// If true, consumption() also uses the consumed_paths and emptied_fields
  /// of the callees in the component, and only removes paths from them (the
  /// fixpoint of perf_compute_summaries); otherwise a walk through a callee
  /// in the component is not consuming.
  bool component_consumption = false;

  /// Recompute function_summaryt::consumed_paths and emptied_fields of
  /// \p function from \p facts and the current summaries.
  /// \return true if they changed
  bool consume(const irep_idt &function, const perf_body_factst &facts);

private:
  const goto_functionst &goto_functions;
  const namespacet &ns;
  const perf_type_factst &type_facts;
  summariest &summaries;

  perf_effectst callee_effects(const irep_idt &callee) const;
  const function_summaryt *find_summary(const irep_idt &callee) const
  {
    const auto entry = summaries.find(callee);
    return entry == summaries.end() ? nullptr : &entry->second;
  }
  /// \return true if the facts of \p callee about the object at
  ///   \p argument may be substituted
  bool substitutable(const irep_idt &callee, const perf_patht &argument) const
  {
    return perf_summary_root(argument) &&
           (argument.steps.empty() || component.count(callee) == 0);
  }
  /// \return \p path, a fact of \p callee rooted at one of its parameters
  ///   or at a global, in terms of the caller at \p call, if it may be
  ///   substituted (a path rooted at a global is the same in the caller)
  std::optional<perf_patht> lift(
    const perf_call_sitet &call,
    const irep_idt &callee,
    const perf_patht &path) const
  {
    if(path.root == perf_patht::roott::GLOBAL)
    {
      if(path.depth >= perf_max_global_depth)
        return {};
      perf_patht lifted = path;
      ++lifted.depth;
      return lifted;
    }
    if(path.parameter >= call.object.size() || !call.object[path.parameter])
      return {};
    const perf_patht &argument = *call.object[path.parameter];
    if(!substitutable(callee, argument))
      return {};
    return perf_substitute(path, argument);
  }
  void
  traversals(const perf_body_factst &facts, function_summaryt &summary) const;
  void accumulations(const perf_body_factst &facts, function_summaryt &summary)
    const;
  void cost(const perf_body_factst &facts, function_summaryt &summary) const;
  void caps(const perf_body_factst &facts, function_summaryt &summary) const;
  void steps(const perf_body_factst &facts, function_summaryt &summary) const;
  /// Compute function_summaryt::removals of \p function (F9c): the
  /// removals and positional insertions of the library tables called by its
  /// own code (GLib's arrays, lists and strings, a `memmove` that consumes
  /// the front of a buffer) and those of its callees, lifted.
  void removals(
    const irep_idt &function,
    const perf_body_factst &facts,
    function_summaryt &summary) const;
  /// Compute function_summaryt::net_grown_fields of \p function (after
  /// cost).
  void net_growth(
    const irep_idt &function,
    const perf_body_factst &facts,
    function_summaryt &summary) const;
  /// Compute function_summaryt::emptied_fields and consumed_paths of
  /// \p function (after cost).
  void consumption(
    const irep_idt &function,
    const perf_body_factst &facts,
    function_summaryt &summary) const;
  /// Compute function_summaryt::growth_conditions (after cost, caps and
  /// steps).
  void growth_conditions(
    const perf_body_factst &facts,
    function_summaryt &summary) const;
  /// Remove the facts about global scalars (global_scalar) from \p summary.
  void prune_global_scalars(function_summaryt &summary) const;
  void returns(const perf_body_factst &facts, function_summaryt &summary) const;
  std::optional<perf_accumulatort>
  wrapped_accumulator(const perf_body_factst &facts) const;
};
} // namespace

perf_effectst summarisert::callee_effects(const irep_idt &callee) const
{
  if(const auto library = perf_library_effects(callee))
    return *library;
  if(const auto *s = find_summary(callee))
    return s->effects;
  perf_effectst unknown;
  unknown.unknown = true;
  return unknown;
}

void summarisert::traversals(
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  // Functions that scan a parameter in a loop, or pass it to a traversal.
  // Only pure ones (or ones that do not write what they read) are redundant
  // traversals (F2); others that also write through the traversed argument
  // are appenders (F4).
  summary.traversal = facts.own_traversal;
  std::set<std::pair<std::size_t, std::vector<perf_path_stept>>> known;
  for(const auto &argument : summary.traversal.arguments)
    known.emplace(argument.pointer, argument.path);
  bool any_comparison = summary.traversal.comparison;
  bool any_scan =
    !summary.traversal.arguments.empty() && !summary.traversal.comparison;
  for(const auto &call : facts.calls)
  {
    const perf_traversalt *callee = perf_library_traversal(call.callee);
    if(callee == nullptr && perf_library_effects(call.callee).has_value())
      continue;
    // A copy: the callee may be the function itself.
    perf_traversalt callee_traversal;
    if(callee == nullptr)
    {
      const auto *s = find_summary(call.callee);
      if(s == nullptr || s->traversal.arguments.empty())
        continue;
      callee_traversal = s->traversal;
      callee = &callee_traversal;
    }
    for(const auto &argument : callee->arguments)
    {
      if(argument.pointer >= call.object.size())
        continue;
      const auto &object = call.object[argument.pointer];
      if(!object.has_value() || !substitutable(call.callee, *object))
        continue;
      perf_patht callee_path;
      callee_path.parameter = argument.pointer;
      callee_path.steps = argument.path;
      const auto path = perf_substitute(callee_path, *object);
      if(
        !path.has_value() ||
        !known.emplace(path->parameter, path->steps).second)
        continue;
      perf_traversed_argumentt traversed = argument;
      traversed.pointer = path->parameter;
      traversed.path = path->steps;
      traversed.length.reset();
      if(
        argument.length.has_value() &&
        *argument.length < call.value_parameter.size())
      {
        traversed.length = call.value_parameter[*argument.length];
      }
      for(const auto &step : object->steps)
      {
        if(!step.field.tag.empty())
          traversed.read_fields.insert(step.field);
      }
      if(traversed.read_fields.size() > perf_effectst::max_written_fields)
        traversed.read_fields = {perf_fieldt::any()};
      traversed.list = callee->list || argument.list;
      summary.traversal.arguments.push_back(traversed);
      summary.traversal.list |= traversed.list;
      if(callee->comparison)
        any_comparison = true;
      else
        any_scan = true;
    }
  }
  summary.traversal.comparison = any_comparison && !any_scan;
}

void summarisert::accumulations(
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  std::set<perf_accumulation_factt> result{
    facts.own_accumulations.begin(), facts.own_accumulations.end()};

  // Reallocations of a parameter's block, to a size computed from a field
  // without a geometric factor.
  for(const auto &reallocation : facts.reallocations)
  {
    bool scaled = false;
    for(const auto &path : reallocation.size.paths)
      scaled |= facts.scaled_fields.count(path) != 0;
    if(
      reallocation.geometric || scaled || !reallocation.stored_back ||
      reallocation.block.root != perf_patht::roott::PARAMETER ||
      reallocation.size.paths.empty())
    {
      continue;
    }
    perf_accumulation_factt fact;
    fact.kind = perf_accumulationt::REALLOC;
    fact.object = reallocation.block;
    for(const auto &path : reallocation.size.paths)
    {
      const auto grown = facts.grown_fields.find(path);
      if(grown != facts.grown_fields.end())
      {
        fact.counter = path;
        fact.increment = grown->second;
        break;
      }
    }
    if(!fact.counter.has_value())
      fact.counter = *reallocation.size.paths.begin();
    result.insert(fact);
  }

  // Accumulations of callees on a parameter's object.
  for(const auto &call : facts.calls)
  {
    const auto *callee = find_summary(call.callee);
    if(callee == nullptr)
      continue;
    const std::vector<perf_accumulation_factt> facts_of_callee =
      callee->accumulations;
    for(const auto &fact : facts_of_callee)
    {
      const auto object = lift(call, call.callee, fact.object);
      if(!object.has_value())
        continue;
      perf_accumulation_factt substituted = fact;
      substituted.object = *object;
      if(substituted.via.empty())
        substituted.via = call.callee;
      if(fact.counter.has_value())
      {
        const auto counter = lift(call, call.callee, *fact.counter);
        if(!counter.has_value())
          continue;
        substituted.counter = counter;
        if(substituted.increment.empty())
        {
          const auto grown = facts.grown_fields.find(*counter);
          if(grown != facts.grown_fields.end())
            substituted.increment = grown->second;
        }
      }
      result.insert(substituted);
    }
  }
  summary.accumulations.assign(result.begin(), result.end());
}

void summarisert::steps(
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  // Collections that this function walks and grows (possibly in different
  // callees).
  summary.steps.clear();
  for(const auto &path : summary.cost.paths)
  {
    const auto grown = summary.grown_fields.find(path);
    if(grown != summary.grown_fields.end())
      summary.steps.emplace(path, grown->second);
    else if(summary.grown_lists.count(path) != 0)
      summary.steps.emplace(path, "1");
  }
  // The steps of each candidate of a call through a function pointer (one
  // call runs one candidate, so walks and growths of different candidates
  // are not combined).
  for(const auto &call : facts.calls)
  {
    if(call.once || find_summary(call.callee) != nullptr)
      continue;
    for(const auto &target : call.targets)
    {
      const auto *callee = find_summary(target);
      if(callee == nullptr || component.count(target) != 0)
        continue;
      const std::map<perf_patht, std::string> callee_steps = callee->steps;
      for(const auto &step : callee_steps)
      {
        if(const auto p = lift(call, target, step.first))
          summary.steps.emplace(*p, step.second);
      }
    }
  }
}

void summarisert::cost(
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  summary.cost = facts.own_cost;
  if(
    (!summary.cost.paths.empty() || !summary.cost.parameters.empty()) &&
    summary.cost.cost_class == perf_costt::classt::CONSTANT)
  {
    summary.cost.cost_class = perf_costt::classt::LINEAR;
  }
  summary.grown_fields = facts.grown_fields;
  summary.reset_fields = facts.reset_fields;
  summary.scaled_fields.clear();
  for(const auto &path : facts.scaled_fields)
  {
    if(perf_summary_root(path))
      summary.scaled_fields.insert(path);
  }
  summary.shrunk_fields = facts.shrunk_fields;
  summary.truncated_fields.clear();
  summary.bounded_fields = facts.bounded_fields;
  summary.bounded_values = facts.bounded_values;
  summary.grown_lists = facts.grown_lists;
  summary.reset_lists = facts.reset_lists;
  summary.buckets = facts.buckets;
  for(const auto &fact : summary.accumulations)
  {
    if(fact.kind == perf_accumulationt::LIST_APPEND)
      summary.grown_lists.insert(fact.object);
  }
  for(const auto &call : facts.calls)
  {
    // A call on a one-time path costs and grows nothing per call.
    if(call.callee.empty() || call.once)
      continue;
    const auto *callee = find_summary(call.callee);
    if(callee == nullptr)
    {
      if(
        !perf_library_effects(call.callee).has_value() &&
        perf_library_traversal(call.callee) == nullptr &&
        !perf_library_linear_cost_argument(call.callee).has_value() &&
        perf_library_accumulator(call.callee) == nullptr)
      {
        summary.cost.cost_class = perf_costt::classt::UNKNOWN;
      }
      continue;
    }
    perf_costt substituted;
    substituted.cost_class = callee->cost.cost_class;
    // A resize (of a growable array or a hash table) is amortised over the
    // additions: its cost is not a cost per call.
    const std::set<perf_patht> paths =
      call.amortised ? std::set<perf_patht>{} : callee->cost.paths;
    const std::map<perf_patht, perf_buckett> buckets = callee->buckets;
    for(const auto &path : paths)
    {
      if(const auto p = lift(call, call.callee, path))
      {
        substituted.paths.insert(*p);
        const auto bucket = buckets.find(path);
        if(bucket == buckets.end())
          continue;
        if(const auto a = lift(call, call.callee, bucket->second.array))
          summary.buckets.emplace(*p, perf_buckett{*a, bucket->second.fixed});
      }
    }
    // (also the cost in its integer arguments: a fortified `memcpy` has a
    // body whose cost is linear in its length parameter)
    for(const auto parameter : callee->cost.parameters)
    {
      if(
        call.amortised || parameter >= call.value.size() ||
        call.growth_arguments.count(parameter) != 0)
      {
        continue;
      }
      const perf_value_termst &terms = call.value[parameter];
      substituted.paths.insert(terms.paths.begin(), terms.paths.end());
      substituted.parameters.insert(
        terms.parameters.begin(), terms.parameters.end());
    }
    summary.cost.add(substituted);
    // Fields that the callee increases, resets, decreases or compares with
    // a capacity (copies: the callee may be the function itself).
    auto substituted_path =
      [&](const perf_patht &path) -> std::optional<perf_patht>
    { return lift(call, call.callee, path); };
    const std::map<perf_patht, std::string> grown_fields = callee->grown_fields;
    for(const auto &grown : grown_fields)
    {
      if(const auto p = substituted_path(grown.first))
        summary.grown_fields.emplace(*p, grown.second);
    }
    const std::set<perf_patht> grown_lists = callee->grown_lists;
    for(const auto &list : grown_lists)
    {
      if(const auto p = substituted_path(list))
        summary.grown_lists.insert(*p);
    }
    const std::set<perf_patht> reset_lists = callee->reset_lists;
    for(const auto &list : reset_lists)
    {
      if(const auto p = substituted_path(list))
        summary.reset_lists.insert(*p);
    }
    for(const auto &pair :
        {std::make_pair(&callee->reset_fields, &summary.reset_fields),
         std::make_pair(&callee->shrunk_fields, &summary.shrunk_fields),
         std::make_pair(&callee->truncated_fields, &summary.truncated_fields),
         std::make_pair(&callee->bounded_fields, &summary.bounded_fields)})
    {
      const std::set<perf_patht> fields = *pair.first;
      for(const auto &path : fields)
      {
        if(const auto p = substituted_path(path))
          pair.second->insert(*p);
      }
    }
    const std::map<perf_patht, mp_integer> bounded_values =
      callee->bounded_values;
    for(const auto &entry : bounded_values)
    {
      if(const auto p = substituted_path(entry.first))
      {
        const auto e = summary.bounded_values.emplace(*p, entry.second);
        if(!e.second && entry.second < e.first->second)
          e.first->second = entry.second;
      }
    }
  }
  if(
    (!summary.cost.paths.empty() || !summary.cost.parameters.empty()) &&
    summary.cost.cost_class == perf_costt::classt::CONSTANT)
  {
    summary.cost.cost_class = perf_costt::classt::LINEAR;
  }
  // Fields that the function saves and restores are as they were after the
  // call, whatever its callees do to them in between.
  for(const auto &path : facts.restored_fields)
  {
    summary.reset_fields.erase(path);
    summary.shrunk_fields.erase(path);
    summary.truncated_fields.erase(path);
  }
  // A field that the function also decreases in its own code is not only
  // truncated.
  for(const auto &path : facts.shrunk_fields)
    summary.truncated_fields.erase(path);
}

/// \return the constant value of \p expr, if it is one (through casts)
static std::optional<mp_integer> constant_value(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(!e.is_constant())
    return {};
  return numeric_cast<mp_integer>(e);
}

/// \return \p e without casts and, for a local with one assignment in
///   \p body (up to three in a chain), its assigned value
static exprt defined_value(const goto_programt &body, const exprt &e)
{
  exprt p = skip_typecast(e);
  for(std::size_t depth = 0; depth < 3 && p.id() == ID_symbol; ++depth)
  {
    std::optional<exprt> value;
    std::size_t definitions = 0;
    for(const auto &instruction : body.instructions)
    {
      if(instruction.is_assign() && instruction.assign_lhs() == p)
      {
        ++definitions;
        value = instruction.assign_rhs();
      }
      else if(instruction.is_function_call() && instruction.call_lhs() == p)
        ++definitions;
    }
    if(definitions != 1 || !value.has_value())
      break;
    p = skip_typecast(*value);
  }
  return p;
}

/// \return true if \p position, a position argument of a call in \p body,
///   is the last item of a collection: `n - 1` for a member `n`
static bool last_item(const goto_programt &body, const exprt &position)
{
  const exprt p = defined_value(body, position);
  return p.id() == ID_minus && p.operands().size() == 2 &&
         skip_typecast(to_minus_expr(p).op1()).is_one() &&
         defined_value(body, to_minus_expr(p).op0()).id() == ID_member;
}

void summarisert::removals(
  const irep_idt &function,
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  summary.removals.clear();
  const symbolt *symbol = nullptr;
  const std::string function_name =
    !ns.lookup(function, symbol) && !symbol->pretty_name.empty()
      ? id2string(symbol->pretty_name)
      : id2string(function);
  const auto f = goto_functions.function_map.find(function);
  if(f == goto_functions.function_map.end())
    return;
  const goto_programt &body = f->second.body;
  for(const auto &call : facts.calls)
  {
    // a Java static initialiser (`C.<clinit>:()V`, called through
    // `C.<clinit_wrapper>` before the class is used) runs once
    if(
      call.callee.empty() || call.once ||
      id2string(call.callee).find(".<clinit") != std::string::npos)
    {
      continue;
    }
    const auto &arguments = call.instruction->call_arguments();
    const std::string where =
      "`" + function_name + "`" + perf_line_of(*call.instruction);
    // The position of a removal or insertion at \p argument of the call:
    // the caller's parameter it is, a removal at the front for 0, none for
    // a negative constant (`g_ptr_array_insert(a, -1, x)` appends).
    auto position = [&](perf_removalt &removal, std::size_t argument)
    {
      if(
        argument < call.value_parameter.size() &&
        call.value_parameter[argument].has_value())
      {
        removal.position = *call.value_parameter[argument];
        return true;
      }
      removal.position.reset();
      if(argument >= arguments.size())
        return true;
      if(last_item(body, arguments[argument]))
        return false;
      const auto value = constant_value(arguments[argument]);
      if(!value.has_value())
        return true;
      if(*value < 0)
        return false;
      if(value->is_zero())
      {
        removal.kind = removal.kind == perf_removal_kindt::INSERT
                         ? perf_removal_kindt::INSERT_FRONT
                         : perf_removal_kindt::FRONT;
      }
      return true;
    };
    if(const auto *callee = find_summary(call.callee))
    {
      // (a copy: the callee may be the function itself)
      const std::map<perf_patht, perf_removalt> callee_removals =
        callee->removals;
      for(const auto &entry : callee_removals)
      {
        const auto p = lift(call, call.callee, entry.first);
        if(!p.has_value())
          continue;
        perf_removalt removal = entry.second;
        if(
          removal.position.has_value() && !position(removal, *removal.position))
          continue;
        if(removal.where.empty())
          removal.where = where;
        summary.removals.emplace(*p, removal);
      }
      continue;
    }
    if(const auto *row = perf_library_removal(call.callee))
    {
      if(
        row->collection >= call.object.size() ||
        !call.object[row->collection].has_value())
      {
        continue;
      }
      // a removal of the head's own item (`l = g_list_remove(l, l->data)`)
      // finds it at once
      if(row->list && row->value.has_value() && *row->value < arguments.size())
      {
        const exprt &value = skip_typecast(arguments[*row->value]);
        if(
          value.id() == ID_member &&
          to_member_expr(value).struct_op().id() == ID_dereference &&
          skip_typecast(
            to_dereference_expr(to_member_expr(value).struct_op()).pointer()) ==
            skip_typecast(arguments[row->collection]))
        {
          continue;
        }
      }
      perf_removalt removal;
      removal.kind = row->kind;
      removal.operation = id2string(call.callee);
      removal.where = where;
      if(row->position.has_value() && !position(removal, *row->position))
        continue;
      summary.removals.emplace(*call.object[row->collection], removal);
      continue;
    }
    // memmove(b, b + k, n): the rest of a buffer moved to its start, as a
    // consumer of the front of a buffer does per record
    if(
      perf_library_memmove(call.callee) && arguments.size() >= 3 &&
      !call.object.empty() && call.object[0].has_value() &&
      !constant_value(arguments[2]).has_value() &&
      perf_advanced_pointer(arguments[0], arguments[1]))
    {
      perf_removalt removal;
      removal.kind = perf_removal_kindt::FRONT;
      removal.operation = id2string(call.callee);
      removal.where = where;
      summary.removals.emplace(*call.object[0], removal);
    }
  }
}

void summarisert::net_growth(
  const irep_idt &function,
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  summary.net_grown_fields.clear();
  std::vector<perf_patht> candidates;
  for(const auto &grown : summary.grown_fields)
  {
    if(
      (summary.reset_fields.count(grown.first) != 0 ||
       summary.shrunk_fields.count(grown.first) != 0) &&
      facts.tested_undo_fields.count(grown.first) == 0)
    {
      candidates.push_back(grown.first);
    }
  }
  const auto f = goto_functions.function_map.find(function);
  if(candidates.empty() || f == goto_functions.function_map.end())
    return;
  const goto_programt &body = f->second.body;
  std::map<unsigned, const perf_call_sitet *> calls;
  for(const auto &call : facts.calls)
    calls.emplace(call.instruction->location_number, &call);
  std::vector<goto_programt::const_targett> instructions;
  std::unordered_map<unsigned, std::size_t> index;
  forall_goto_program_instructions(t, body)
  {
    index.emplace(t->location_number, instructions.size());
    instructions.push_back(t);
  }
  enum class eventt
  {
    NONE,
    OWN_GROWTH,
    CALL_GROWTH,
    UNDO
  };
  for(const auto &path : candidates)
  {
    auto own = [&path](
                 const std::map<perf_patht, std::set<unsigned>> &sites,
                 unsigned location)
    {
      const auto entry = sites.find(path);
      return entry != sites.end() && entry->second.count(location) != 0;
    };
    auto event = [&](goto_programt::const_targett t)
    {
      if(own(facts.undo_sites, t->location_number))
        return eventt::UNDO;
      if(own(facts.growth_sites, t->location_number))
        return eventt::OWN_GROWTH;
      const auto c = calls.find(t->location_number);
      if(c == calls.end() || c->second->callee.empty() || c->second->once)
        return eventt::NONE;
      const perf_call_sitet &call = *c->second;
      const function_summaryt *callee = find_summary(call.callee);
      if(callee == nullptr)
        return eventt::NONE;
      auto lifts_to = [&](const perf_patht &p)
      { return lift(call, call.callee, p) == path; };
      bool grows = false;
      for(const auto &grown : callee->grown_fields)
        grows |= lifts_to(grown.first);
      bool undoes = false;
      for(const auto *set : {&callee->reset_fields, &callee->shrunk_fields})
      {
        for(const auto &p : *set)
          undoes |= lifts_to(p);
      }
      bool net = false;
      for(const auto &p : callee->net_grown_fields)
        net |= lifts_to(p);
      if(undoes && !net)
        return eventt::UNDO;
      return grows ? eventt::CALL_GROWTH : eventt::NONE;
    };
    std::vector<eventt> events;
    events.reserve(instructions.size());
    for(const auto &t : instructions)
      events.push_back(event(t));
    // A growth from which an undo is reachable may be undone in the same
    // call (push, work, pop; or a buffer that is flushed after an append):
    // the instructions that can reach an undo.
    std::vector<bool> undone(instructions.size(), false);
    {
      std::vector<std::vector<std::size_t>> predecessors(instructions.size());
      for(std::size_t i = 0; i < instructions.size(); ++i)
      {
        for(const auto &successor : body.get_successors(instructions[i]))
          predecessors[index.at(successor->location_number)].push_back(i);
      }
      std::vector<std::size_t> pending;
      for(std::size_t i = 0; i < instructions.size(); ++i)
      {
        if(events[i] == eventt::UNDO)
          pending.push_back(i);
      }
      while(!pending.empty())
      {
        const std::size_t i = pending.back();
        pending.pop_back();
        for(const std::size_t p : predecessors[i])
        {
          if(!undone[p])
          {
            undone[p] = true;
            pending.push_back(p);
          }
        }
      }
    }
    // Bit 1: a path from the entry without growth or undoing, bit 2: one
    // with growth and without undoing.
    std::vector<unsigned char> in(instructions.size(), 0);
    std::vector<std::size_t> work;
    if(!instructions.empty())
    {
      in[0] = 1;
      work.push_back(0);
    }
    bool net = false;
    while(!work.empty() && !net)
    {
      const std::size_t i = work.back();
      work.pop_back();
      const goto_programt::const_targett t = instructions[i];
      unsigned char out = in[i];
      switch(events[i])
      {
      case eventt::NONE:
        break;
      case eventt::OWN_GROWTH:
        if(!undone[i])
          out = out != 0 ? 2 : 0;
        break;
      case eventt::CALL_GROWTH:
        if(!undone[i])
          out = out != 0 ? (out | 2) : 0;
        break;
      case eventt::UNDO:
        out = 0;
        break;
      }
      if(t->is_end_function())
      {
        net = (out & 2) != 0;
        continue;
      }
      for(const auto &successor : body.get_successors(t))
      {
        const std::size_t j = index.at(successor->location_number);
        if((in[j] | out) != in[j])
        {
          in[j] |= out;
          work.push_back(j);
        }
      }
    }
    if(net)
      summary.net_grown_fields.insert(path);
  }
}

bool summarisert::consume(
  const irep_idt &function,
  const perf_body_factst &facts)
{
  function_summaryt &summary = summaries[function];
  const std::set<perf_patht> consumed = summary.consumed_paths;
  const std::set<perf_patht> emptied = summary.emptied_fields;
  consumption(function, facts, summary);
  prune_global_scalars(summary);
  if(component_consumption)
  {
    // Only remove: the sets decrease from the optimistic start.
    auto intersect =
      [](std::set<perf_patht> &now, const std::set<perf_patht> &before)
    {
      for(auto it = now.begin(); it != now.end();)
        it = before.count(*it) == 0 ? now.erase(it) : std::next(it);
    };
    intersect(summary.consumed_paths, consumed);
    intersect(summary.emptied_fields, emptied);
  }
  return summary.consumed_paths != consumed ||
         summary.emptied_fields != emptied;
}

void summarisert::consumption(
  const irep_idt &function,
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  // (computed before they are set: the function may call itself)
  std::set<perf_patht> emptied_fields;
  std::set<perf_patht> consumed_paths;
  const auto f = goto_functions.function_map.find(function);
  if(f == goto_functions.function_map.end())
  {
    summary.emptied_fields.clear();
    summary.consumed_paths.clear();
    return;
  }
  const goto_programt &body = f->second.body;
  // What each call does to each path, in terms of the caller: the callee
  // empties it, walks it, or walks it only consumingly. Callees in the
  // component are not used (their summaries may not be final).
  struct call_factst
  {
    std::set<perf_patht> emptied;
    std::set<perf_patht> walked;
    std::set<perf_patht> consumed;
  };
  std::map<unsigned, call_factst> calls;
  std::set<perf_patht> candidates;
  for(const auto &[path, sites] : facts.empty_sites)
    candidates.insert(path);
  for(const auto &call : facts.calls)
  {
    if(call.callee.empty() || call.once)
      continue;
    const function_summaryt *callee = find_summary(call.callee);
    if(callee == nullptr)
      continue;
    call_factst &c = calls[call.instruction->location_number];
    const bool final =
      component_consumption || component.count(call.callee) == 0;
    if(!call.amortised)
    {
      for(const auto &path : callee->cost.paths)
      {
        if(const auto p = lift(call, call.callee, path))
        {
          c.walked.insert(*p);
          if(final && callee->consumed_paths.count(path) != 0)
          {
            c.consumed.insert(*p);
            candidates.insert(*p);
          }
        }
      }
      for(const auto parameter : callee->cost.parameters)
      {
        if(
          parameter < call.value.size() &&
          call.growth_arguments.count(parameter) == 0)
        {
          const auto &terms = call.value[parameter].paths;
          c.walked.insert(terms.begin(), terms.end());
        }
      }
    }
    if(!final)
      continue;
    for(const auto &path : callee->emptied_fields)
    {
      if(const auto p = lift(call, call.callee, path))
      {
        c.emptied.insert(*p);
        candidates.insert(*p);
      }
    }
  }
  std::vector<goto_programt::const_targett> instructions;
  std::unordered_map<unsigned, std::size_t> index;
  forall_goto_program_instructions(t, body)
  {
    index.emplace(t->location_number, instructions.size());
    instructions.push_back(t);
  }
  if(candidates.empty() || instructions.empty())
  {
    summary.emptied_fields.clear();
    summary.consumed_paths.clear();
    return;
  }
  std::vector<std::vector<std::size_t>> successors(instructions.size());
  std::vector<std::vector<std::size_t>> predecessors(instructions.size());
  for(std::size_t i = 0; i < instructions.size(); ++i)
  {
    for(const auto &successor : body.get_successors(instructions[i]))
    {
      const std::size_t j = index.at(successor->location_number);
      successors[i].push_back(j);
      predecessors[j].push_back(i);
    }
  }
  auto sites_of = [](
                    const std::map<perf_patht, std::set<unsigned>> &sites,
                    const perf_patht &path) -> const std::set<unsigned> *
  {
    const auto entry = sites.find(path);
    return entry == sites.end() ? nullptr : &entry->second;
  };
  for(const auto &path : candidates)
  {
    // The instructions that empty the path.
    std::vector<bool> empties(instructions.size(), false);
    for(std::size_t i = 0; i < instructions.size(); ++i)
    {
      const unsigned location = instructions[i]->location_number;
      const auto *own = sites_of(facts.empty_sites, path);
      const auto c = calls.find(location);
      empties[i] = (own != nullptr && own->count(location) != 0) ||
                   (c != calls.end() && c->second.emptied.count(path) != 0);
    }
    // Instructions reachable from the entry, and those from which the end
    // is reachable, on paths that do not empty the path.
    std::vector<bool> from_entry(instructions.size(), false);
    std::vector<bool> to_end(instructions.size(), false);
    std::vector<std::size_t> work;
    if(!empties[0])
    {
      from_entry[0] = true;
      work.push_back(0);
    }
    while(!work.empty())
    {
      const std::size_t i = work.back();
      work.pop_back();
      for(const std::size_t j : successors[i])
      {
        if(!empties[j] && !from_entry[j])
        {
          from_entry[j] = true;
          work.push_back(j);
        }
      }
    }
    bool emptied = true;
    for(std::size_t i = 0; i < instructions.size(); ++i)
    {
      if(instructions[i]->is_end_function() && !empties[i])
      {
        emptied &= !from_entry[i];
        to_end[i] = true;
        work.push_back(i);
      }
    }
    while(!work.empty())
    {
      const std::size_t i = work.back();
      work.pop_back();
      for(const std::size_t j : predecessors[i])
      {
        if(!empties[j] && !to_end[j])
        {
          to_end[j] = true;
          work.push_back(j);
        }
      }
    }
    if(emptied)
      emptied_fields.insert(path);
    if(summary.cost.paths.count(path) == 0)
      continue;
    // Every walk of the path is on paths that empty it: the function's own
    // walks (walk_sites) and its calls that walk it, unless the callee's
    // walk consumes it itself.
    bool walks = false;
    bool consumed = true;
    for(std::size_t i = 0; i < instructions.size() && consumed; ++i)
    {
      const unsigned location = instructions[i]->location_number;
      const auto *own = sites_of(facts.walk_sites, path);
      const auto c = calls.find(location);
      const bool own_walk = own != nullptr && own->count(location) != 0;
      const bool call_walk =
        c != calls.end() && c->second.walked.count(path) != 0;
      if(!own_walk && !call_walk)
        continue;
      walks = true;
      if(!own_walk && c != calls.end() && c->second.consumed.count(path) != 0)
      {
        continue;
      }
      consumed = empties[i] || !from_entry[i] || !to_end[i];
    }
    // (cost.paths holds the paths of own_cost, which are all in walk_sites,
    // and those of the calls)
    if(walks && consumed)
      consumed_paths.insert(path);
  }
  summary.emptied_fields = std::move(emptied_fields);
  summary.consumed_paths = std::move(consumed_paths);
}

void summarisert::caps(
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  summary.caps.clear();
  summary.flag_growth.clear();
  summary.empty_growth.clear();
  // For each collection, the sites that grow it (own growths and calls),
  // each with the caps checked before it and whether it only runs when a
  // flag is set.
  struct sitet
  {
    std::set<perf_capt> caps;
    std::optional<perf_flag_conditiont> flag;
    /// The collections that the site only grows while they are empty.
    std::set<perf_patht> empty;
  };
  std::map<perf_patht, std::vector<sitet>> sites;
  auto local = [&facts](unsigned location)
  {
    sitet site;
    for(const auto &guard : facts.guards)
    {
      if(guard.guarded.count(location) != 0)
        site.caps.insert(guard.cap);
    }
    for(const auto &guard : facts.flag_guards)
    {
      if(guard.guarded.count(location) != 0 && !site.flag.has_value())
        site.flag = guard.condition;
    }
    for(const auto &guard : facts.empty_guards)
    {
      if(guard.second.count(location) != 0)
        site.empty.insert(guard.first);
    }
    return site;
  };
  for(const auto &entry : facts.growth_sites)
  {
    for(const auto location : entry.second)
      sites[entry.first].push_back(local(location));
  }
  // Appends after a walk are not recorded with their site: no caps.
  std::set<perf_patht> unknown_sites;
  for(const auto &fact : facts.own_accumulations)
  {
    if(fact.kind == perf_accumulationt::LIST_APPEND)
      unknown_sites.insert(fact.object);
  }
  for(const auto &call : facts.calls)
  {
    if(call.once)
      continue;
    // The callee, or the candidates of a call through a function pointer,
    // of which the summary has the steps (see steps()).
    std::vector<std::pair<irep_idt, bool>> callees;
    if(find_summary(call.callee) != nullptr)
      callees.emplace_back(call.callee, false);
    else
    {
      for(const auto &target : call.targets)
      {
        if(find_summary(target) != nullptr && component.count(target) == 0)
          callees.emplace_back(target, true);
      }
    }
    const sitet here = local(call.instruction->location_number);
    for(const auto &entry : callees)
    {
      const function_summaryt *callee = find_summary(entry.first);
      auto substituted_path =
        [&](const perf_patht &path) -> std::optional<perf_patht>
      { return lift(call, entry.first, path); };
      // Copies: the callee may be the function itself.
      const std::map<perf_patht, std::set<perf_capt>> callee_caps =
        callee->caps;
      const std::map<perf_patht, perf_flag_conditiont> callee_flags =
        callee->flag_growth;
      std::set<perf_patht> callee_empty;
      for(const auto &path : callee->empty_growth)
      {
        if(const auto p = substituted_path(path))
          callee_empty.insert(*p);
      }
      std::set<perf_patht> grown;
      if(entry.second)
      {
        for(const auto &step : callee->steps)
          grown.insert(step.first);
      }
      else
      {
        for(const auto &g : callee->grown_fields)
          grown.insert(g.first);
        grown.insert(callee->grown_lists.begin(), callee->grown_lists.end());
        for(const auto &fact : callee->accumulations)
        {
          if(fact.kind == perf_accumulationt::LIST_APPEND)
            grown.insert(fact.object);
        }
      }
      const auto &arguments = call.instruction->call_arguments();
      for(const auto &path : grown)
      {
        const auto p = substituted_path(path);
        if(!p.has_value())
          continue;
        sitet site = here;
        if(callee_empty.count(*p) != 0)
          site.empty.insert(*p);
        const auto c = callee_caps.find(path);
        if(c != callee_caps.end())
        {
          for(const auto &cap : c->second)
          {
            if(const auto counter = substituted_path(cap.counter))
            {
              perf_capt substituted = cap;
              substituted.counter = *counter;
              site.caps.insert(substituted);
            }
          }
        }
        const auto f = callee_flags.find(path);
        if(f != callee_flags.end() && !site.flag.has_value())
        {
          const std::optional<std::size_t> parameter = f->second.parameter;
          const std::optional<bool> value =
            parameter.has_value() && *parameter < arguments.size()
              ? perf_flag_set(arguments[*parameter], f->second.mask)
              : std::optional<bool>{};
          // The argument clears the flag: no growth at this call.
          if(value == false)
            continue;
          if(!value.has_value())
          {
            perf_flag_conditiont condition{{}, f->second.mask};
            if(
              parameter.has_value() && *parameter < call.value_parameter.size())
            {
              condition.parameter = call.value_parameter[*parameter];
            }
            site.flag = condition;
          }
        }
        sites[*p].push_back(std::move(site));
      }
    }
  }
  for(const auto &entry : sites)
  {
    if(unknown_sites.count(entry.first) != 0)
      continue;
    std::optional<std::set<perf_capt>> common;
    bool conditional = true;
    bool empty = true;
    std::optional<perf_flag_conditiont> flag;
    for(const auto &site : entry.second)
    {
      empty &= site.empty.count(entry.first) != 0;
      if(!common.has_value())
        common = site.caps;
      else
      {
        std::set<perf_capt> both;
        for(const auto &cap : *common)
        {
          if(site.caps.count(cap) != 0)
            both.insert(cap);
        }
        common = std::move(both);
      }
      if(!site.flag.has_value())
        conditional = false;
      else if(!flag.has_value())
        flag = site.flag;
      else if(
        flag->parameter != site.flag->parameter ||
        flag->mask != site.flag->mask)
      {
        flag->parameter.reset();
      }
    }
    if(common.has_value() && !common->empty())
      summary.caps[entry.first] = std::move(*common);
    if(empty && !entry.second.empty())
      summary.empty_growth.insert(entry.first);
    if(
      conditional && flag.has_value() &&
      summary.grown_fields.count(entry.first) != 0)
    {
      summary.flag_growth[entry.first] = *flag;
    }
  }
}

std::string as_string(perf_growth_conditiont::kindt kind)
{
  switch(kind)
  {
  case perf_growth_conditiont::kindt::UNCONDITIONAL:
    return "unconditional";
  case perf_growth_conditiont::kindt::NEW_KEY:
    return "new key";
  case perf_growth_conditiont::kindt::GUARDED:
    return "guarded";
  }
  UNREACHABLE;
}

/// \return the condition of a growth that runs under \p outer (a site in a
///   caller) of a growth with condition \p inner (in the callee), whose key
///   parameters \p inner_key are already in terms of the caller
static perf_growth_conditiont combine_conditions(
  const perf_growth_conditiont &outer,
  const perf_growth_conditiont &inner,
  const perf_value_termst &inner_key)
{
  using kindt = perf_growth_conditiont::kindt;
  perf_growth_conditiont result;
  const bool new_key =
    outer.kind == kindt::NEW_KEY || inner.kind == kindt::NEW_KEY;
  const bool guarded = outer.kind == kindt::GUARDED ||
                       inner.kind == kindt::GUARDED || outer.also_guarded ||
                       inner.also_guarded;
  if(new_key)
  {
    result.kind = kindt::NEW_KEY;
    result.also_guarded = guarded;
    if(outer.kind == kindt::NEW_KEY)
    {
      result.key_parameters = outer.key_parameters;
      result.key_other = outer.key_other;
    }
    if(inner.kind == kindt::NEW_KEY)
    {
      result.key_parameters.insert(
        inner_key.parameters.begin(), inner_key.parameters.end());
      result.key_other |= inner_key.other;
    }
    result.text = inner.kind == kindt::NEW_KEY ? inner.text : outer.text;
  }
  else if(guarded)
  {
    result.kind = kindt::GUARDED;
    result.text = inner.kind == kindt::GUARDED && !inner.text.empty()
                    ? inner.text
                    : outer.text;
  }
  else
    result.kind = kindt::UNCONDITIONAL;
  return result;
}

void summarisert::growth_conditions(
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  using kindt = perf_growth_conditiont::kindt;
  using guard_kindt = perf_site_conditiont::guardt::kindt;
  summary.growth_conditions.clear();
  // For each collection, the condition of each site that grows it; sites
  // that only add the first item (a test that it is empty) separately.
  std::map<perf_patht, std::vector<perf_growth_conditiont>> sites;
  std::set<perf_patht> first_only;
  // The sites that grow each collection whenever they run: the function's
  // own growths, and calls whose callee grows it on every call. If every
  // path to a return passes one of them, the growth is unconditional (also
  // if no single one is on every path: both branches of a sorted insertion
  // link the node).
  std::map<perf_patht, std::set<unsigned>> every_run;
  // The condition of the site at \p location for collection \p grown.
  auto here = [&](unsigned location, const perf_patht &grown)
    -> std::optional<perf_growth_conditiont>
  {
    perf_growth_conditiont result;
    const auto entry = facts.site_conditions.find(location);
    if(entry == facts.site_conditions.end())
      return result;
    const perf_site_conditiont &site = entry->second;
    if(site.unavoidable)
    {
      result.kind = kindt::UNCONDITIONAL;
      return result;
    }
    bool search = false;
    bool other = false;
    std::string search_text;
    std::string other_text;
    for(const auto &guard : site.guards)
    {
      if(guard.kind == guard_kindt::EMPTY && guard.searched.count(grown) != 0)
        return {};
      bool searches = false;
      irep_idt lookup;
      if(guard.kind == guard_kindt::SEARCH && guard.searched.count(grown) != 0)
      {
        searches = true;
        result.key_parameters.insert(
          guard.key_parameters.begin(), guard.key_parameters.end());
        result.key_other |= guard.key_other;
      }
      else if(guard.kind == guard_kindt::RESULT)
      {
        // A test of the result of a call whose cost is linear in the grown
        // collection (a lookup): the key is its other arguments; the site
        // must be on the edge on which it found nothing. A test of another
        // call's result is an error check.
        bool found = false;
        perf_value_termst key;
        for(const auto c : guard.calls)
        {
          const perf_call_sitet &call = facts.calls[c];
          const function_summaryt *callee = find_summary(call.callee);
          if(callee == nullptr)
            continue;
          const std::set<perf_patht> paths = callee->cost.paths;
          for(const auto &path : paths)
          {
            const auto p = lift(call, call.callee, path);
            if(!p.has_value() || !(*p == grown))
              continue;
            found = true;
            lookup = call.callee;
            for(std::size_t i = 0; i < call.key_terms.size(); ++i)
            {
              if(
                path.root == perf_patht::roott::PARAMETER &&
                path.parameter == i)
              {
                continue;
              }
              key.parameters.insert(
                call.key_terms[i].parameters.begin(),
                call.key_terms[i].parameters.end());
              key.other |= call.key_terms[i].other;
            }
          }
        }
        if(found && guard.not_found)
        {
          searches = true;
          result.key_parameters.insert(
            key.parameters.begin(), key.parameters.end());
          result.key_other |= key.other;
        }
        else if(found)
        {
          // Grows only if the lookup found something.
          if(!other)
            other_text = guard.text + guard.where;
          other = true;
        }
      }
      if(searches)
      {
        if(!search)
        {
          search_text = (guard.kind == guard_kindt::RESULT
                           ? "the search by `" + id2string(lookup) + "`"
                           : std::string{"the search"}) +
                        guard.where + " finds no match";
        }
        search = true;
      }
      else if(
        guard.kind == guard_kindt::SEARCH || guard.kind == guard_kindt::OTHER ||
        guard.kind == guard_kindt::EMPTY ||
        (guard.kind == guard_kindt::NOT_EMPTY &&
         guard.searched.count(grown) == 0))
      {
        if(!other)
          other_text = guard.text + guard.where;
        other = true;
      }
    }
    if(search)
    {
      result.kind = kindt::NEW_KEY;
      result.also_guarded = other;
      result.text = search_text;
    }
    else if(other)
    {
      result.kind = kindt::GUARDED;
      result.text = other_text;
    }
    else
      result.kind = kindt::UNCONDITIONAL;
    return result;
  };
  auto add = [&](
               const perf_patht &grown,
               const std::optional<perf_growth_conditiont> &condition)
  {
    if(condition.has_value())
      sites[grown].push_back(*condition);
    else
      first_only.insert(grown);
  };
  for(const auto *own : {&facts.growth_sites, &facts.append_sites})
  {
    for(const auto &entry : *own)
    {
      for(const auto location : entry.second)
      {
        add(entry.first, here(location, entry.first));
        every_run[entry.first].insert(location);
      }
    }
  }
  for(const auto &call : facts.calls)
  {
    if(call.once)
      continue;
    // As in caps(): the callee, or the steps of each candidate of a call
    // through a function pointer.
    std::vector<std::pair<irep_idt, bool>> callees;
    if(find_summary(call.callee) != nullptr)
      callees.emplace_back(call.callee, false);
    else
    {
      for(const auto &target : call.targets)
      {
        if(find_summary(target) != nullptr && component.count(target) == 0)
          callees.emplace_back(target, true);
      }
    }
    for(const auto &entry : callees)
    {
      const function_summaryt *callee = find_summary(entry.first);
      std::set<perf_patht> grown;
      if(entry.second)
      {
        for(const auto &step : callee->steps)
          grown.insert(step.first);
      }
      else
      {
        for(const auto &g : callee->grown_fields)
          grown.insert(g.first);
        grown.insert(callee->grown_lists.begin(), callee->grown_lists.end());
      }
      // Copies: the callee may be the function itself.
      const std::map<perf_patht, perf_growth_conditiont> conditions =
        callee->growth_conditions;
      for(const auto &path : grown)
      {
        const auto p = lift(call, entry.first, path);
        if(!p.has_value())
          continue;
        const auto outer = here(call.instruction->location_number, *p);
        if(!outer.has_value())
        {
          first_only.insert(*p);
          continue;
        }
        const auto c = conditions.find(path);
        const perf_growth_conditiont inner =
          c != conditions.end() ? c->second : perf_growth_conditiont{};
        if(inner.kind == kindt::UNCONDITIONAL)
          every_run[*p].insert(call.instruction->location_number);
        // The callee's key in terms of the arguments of this call.
        perf_value_termst key;
        for(const auto k : inner.key_parameters)
        {
          if(k < call.key_terms.size())
          {
            key.parameters.insert(
              call.key_terms[k].parameters.begin(),
              call.key_terms[k].parameters.end());
            key.other |= call.key_terms[k].other;
          }
          else
            key.other = true;
        }
        key.other |= inner.key_other;
        sites[*p].push_back(combine_conditions(*outer, inner, key));
      }
    }
  }
  std::set<perf_patht> grown;
  for(const auto &g : summary.grown_fields)
    grown.insert(g.first);
  grown.insert(summary.grown_lists.begin(), summary.grown_lists.end());
  for(const auto &step : summary.steps)
    grown.insert(step.first);
  for(const auto &path : grown)
  {
    const auto entry = sites.find(path);
    if(entry == sites.end())
    {
      // Only the first item (while it is empty): at most once per
      // emptying.
      if(first_only.count(path) != 0)
      {
        perf_growth_conditiont condition;
        condition.text = "it is empty (the first item only)";
        summary.growth_conditions.emplace(path, condition);
      }
      continue;
    }
    perf_growth_conditiont result;
    bool all_new_key = true;
    bool any_unconditional = false;
    for(const auto &site : entry->second)
    {
      any_unconditional |= site.kind == kindt::UNCONDITIONAL;
      all_new_key &= site.kind == kindt::NEW_KEY;
    }
    const auto runs = every_run.find(path);
    if(runs != every_run.end() && perf_unavoidable(facts, runs->second))
      any_unconditional = true;
    if(any_unconditional)
      result.kind = kindt::UNCONDITIONAL;
    else if(all_new_key)
    {
      result.kind = kindt::NEW_KEY;
      for(const auto &site : entry->second)
      {
        result.key_parameters.insert(
          site.key_parameters.begin(), site.key_parameters.end());
        result.key_other |= site.key_other;
        result.also_guarded |= site.also_guarded;
        if(result.text.empty())
          result.text = site.text;
      }
    }
    else
    {
      for(const auto &site : entry->second)
      {
        if(site.kind == kindt::GUARDED && result.text.empty())
          result.text = site.text;
      }
    }
    // The parameter that the collection is rooted at is the collection, not
    // the key (its object is the owner that the growth writes).
    if(
      result.kind == kindt::NEW_KEY &&
      path.root == perf_patht::roott::PARAMETER &&
      result.key_parameters.erase(path.parameter) != 0 &&
      result.key_parameters.empty())
    {
      result.key_other = true;
    }
    summary.growth_conditions.emplace(path, result);
  }
}

std::optional<perf_accumulatort>
summarisert::wrapped_accumulator(const perf_body_factst &facts) const
{
  // A function that returns the result of reallocating its argument, to a
  // size given by its arguments.
  std::optional<perf_accumulatort> result;
  for(const auto &source : facts.return_sources)
  {
    if(source.kind == perf_return_sourcet::kindt::FRESH)
      continue;
    if(
      source.kind != perf_return_sourcet::kindt::CALL ||
      !source.call.has_value())
      return {};
    const perf_accumulatort *callee = perf_library_accumulator(source.callee);
    if(callee == nullptr)
    {
      const auto *s = find_summary(source.callee);
      if(s == nullptr || !s->accumulator.has_value())
        return {};
      callee = &*s->accumulator;
    }
    if(
      callee->kind != perf_accumulationt::REALLOC ||
      source.argument != callee->target)
      return {};
    perf_accumulatort wrapper{
      perf_accumulationt::REALLOC, source.parameter, {}};
    const auto &arguments = (*source.call)->call_arguments();
    for(const auto i : callee->size_arguments)
    {
      if(i >= arguments.size())
        return {};
      const exprt &size = skip_typecast(arguments[i]);
      bool found = false;
      for(const auto &call : facts.calls)
      {
        if(call.instruction == *source.call && call.value_parameter[i])
        {
          wrapper.size_arguments.push_back(*call.value_parameter[i]);
          found = true;
        }
      }
      if(!found || size.id() != ID_symbol)
        return {};
    }
    if(
      result.has_value() && (result->target != wrapper.target ||
                             result->size_arguments != wrapper.size_arguments))
    {
      return {};
    }
    result = wrapper;
  }
  return result;
}

void summarisert::returns(
  const perf_body_factst &facts,
  function_summaryt &summary) const
{
  // Functions that return (the start of) the object an argument points to.
  // Library functions do so if they append to or copy into their first
  // argument.
  auto returns_argument =
    [this](const irep_idt &callee) -> std::optional<std::size_t>
  {
    if(
      perf_library_accumulator(callee) != nullptr ||
      perf_library_string_overwrite(callee))
    {
      return 0;
    }
    const auto *s = find_summary(callee);
    if(s == nullptr)
      return {};
    return s->returns_argument;
  };
  using sourcet = perf_return_sourcet;
  std::optional<std::size_t> result;
  bool valid = true;
  bool fresh = !facts.return_sources.empty();
  auto allocator = [&](const irep_idt &callee)
  {
    const auto effects = perf_library_effects(callee);
    const auto *s = find_summary(callee);
    return (effects.has_value() && effects->allocates && !effects->unknown &&
            effects->written_arguments.empty()) ||
           (s != nullptr && s->returns_fresh);
  };
  for(const auto &source : facts.return_sources)
  {
    if(source.kind == sourcet::kindt::FRESH)
      continue;
    if(source.kind == sourcet::kindt::CALL_FRESH)
    {
      const bool fresh_call = allocator(source.callee);
      fresh &= fresh_call;
      if(!fresh_call)
        valid = false;
      continue;
    }
    // A call that is passed a parameter (a pool, a size) but returns fresh
    // memory.
    if(source.kind == sourcet::kindt::CALL && allocator(source.callee))
    {
      valid = false;
      continue;
    }
    fresh = false;
    std::optional<std::size_t> parameter;
    if(source.kind == sourcet::kindt::PARAMETER)
      parameter = source.parameter;
    else if(
      source.kind == sourcet::kindt::CALL &&
      returns_argument(source.callee) == source.argument)
    {
      parameter = source.parameter;
    }
    if(!parameter.has_value() || (result.has_value() && result != parameter))
      valid = false;
    result = parameter;
  }
  if(!valid)
    result.reset();
  // Only grow from "unknown" to a parameter, to guarantee termination.
  if(!summary.returns_argument.has_value())
    summary.returns_argument = result;
  summary.returns_fresh = fresh;
  summary.returns_last = facts.returns_last;
  summary.returns_load = facts.returns_load;
  summary.returns_scaled = facts.returns_scaled;
  summary.own_written_fields = facts.own_effects.written_fields;
  // Pointer members that the function or its callees set to a new object.
  std::set<perf_fieldt> switched = facts.switched_fields;
  for(const auto &call : facts.calls)
  {
    for(const auto &target : call.targets)
    {
      const auto *callee = find_summary(target);
      if(callee == nullptr)
        continue;
      const std::set<perf_fieldt> fields = callee->switched_fields;
      switched.insert(fields.begin(), fields.end());
    }
  }
  if(switched.size() > perf_effectst::max_written_fields)
    switched = {perf_fieldt::any()};
  summary.switched_fields = std::move(switched);
  summary.accumulator = wrapped_accumulator(facts);
}

bool summarisert::summarise(
  const irep_idt &function,
  const perf_body_factst &facts)
{
  function_summaryt &summary = summaries[function];
  bool changed = summary.effects.join(facts.own_effects);
  for(const auto &call : facts.calls)
  {
    if(call.targets.empty())
      continue;
    perf_effectst callee;
    for(const auto &target : call.targets)
      callee.join(callee_effects(target));
    perf_effectst effects_of_call;
    effects_of_call.io = callee.io;
    effects_of_call.allocates = callee.allocates;
    effects_of_call.unknown = callee.unknown;
    effects_of_call.untyped_writes_anywhere = callee.untyped_writes_anywhere;
    effects_of_call.written_fields = callee.written_fields;
    effects_of_call.written_globals = callee.written_globals;
    for(std::size_t i = 0; i < call.argument_writes.size(); ++i)
    {
      // (untyped_writes_anywhere is already in effects_of_call)
      if(
        callee.unknown || callee.written_arguments.count(i) != 0 ||
        (callee.written_arguments_from.has_value() &&
         i >= *callee.written_arguments_from))
      {
        effects_of_call.join(call.argument_writes[i]);
      }
    }
    changed |= summary.effects.join(effects_of_call);
  }
  traversals(facts, summary);
  accumulations(facts, summary);
  cost(facts, summary);
  net_growth(function, facts, summary);
  consumption(function, facts, summary);
  caps(facts, summary);
  steps(facts, summary);
  removals(function, facts, summary);
  growth_conditions(facts, summary);
  returns(facts, summary);
  summary.cached_appends = facts.own_cached_appends;
  summary.tail_walks = facts.own_tail_walks;
  prune_global_scalars(summary);
  return changed;
}

/// \return true if \p path is a global variable itself (a scalar, not a
///   member of a global struct nor what a global pointer points to): not a
///   collection for F7, and the bulk of global facts (counters and flags)
static bool global_scalar(const perf_patht &path)
{
  return path.root == perf_patht::roott::GLOBAL && path.steps.empty();
}

void summarisert::prune_global_scalars(function_summaryt &summary) const
{
  auto prune_set = [](std::set<perf_patht> &paths)
  {
    for(auto it = paths.begin(); it != paths.end();)
      it = global_scalar(*it) ? paths.erase(it) : std::next(it);
  };
  auto prune_map = [](auto &map)
  {
    for(auto it = map.begin(); it != map.end();)
      it = global_scalar(it->first) ? map.erase(it) : std::next(it);
  };
  prune_set(summary.cost.paths);
  prune_set(summary.reset_fields);
  prune_set(summary.shrunk_fields);
  prune_set(summary.truncated_fields);
  prune_set(summary.emptied_fields);
  prune_set(summary.consumed_paths);
  prune_set(summary.scaled_fields);
  prune_set(summary.bounded_fields);
  prune_set(summary.grown_lists);
  prune_set(summary.reset_lists);
  prune_set(summary.empty_growth);
  prune_map(summary.grown_fields);
  prune_map(summary.bounded_values);
  prune_map(summary.steps);
  prune_map(summary.buckets);
  prune_map(summary.removals);
  prune_map(summary.caps);
  prune_map(summary.flag_growth);
  prune_map(summary.growth_conditions);
}

/// \return the strongly connected components of the call graph \p callees,
///   callees before callers (Tarjan's algorithm, iteratively)
static std::vector<std::vector<irep_idt>>
components(const std::map<irep_idt, std::set<irep_idt>> &callees)
{
  std::vector<std::vector<irep_idt>> result;
  std::map<irep_idt, std::size_t> index;
  std::map<irep_idt, std::size_t> low;
  std::set<irep_idt> on_stack;
  std::vector<irep_idt> stack;
  std::size_t next = 0;
  for(const auto &root : callees)
  {
    if(index.count(root.first) != 0)
      continue;
    // (node, iterator position into its callees)
    std::vector<std::pair<irep_idt, std::set<irep_idt>::const_iterator>> work;
    auto visit = [&](const irep_idt &node)
    {
      index[node] = low[node] = next++;
      stack.push_back(node);
      on_stack.insert(node);
      work.emplace_back(node, callees.at(node).begin());
    };
    visit(root.first);
    while(!work.empty())
    {
      const irep_idt node = work.back().first;
      auto &it = work.back().second;
      if(it != callees.at(node).end())
      {
        const irep_idt callee = *it;
        ++it;
        if(callees.count(callee) == 0)
          continue;
        if(index.count(callee) == 0)
          visit(callee);
        else if(on_stack.count(callee) != 0)
          low[node] = std::min(low[node], index[callee]);
        continue;
      }
      work.pop_back();
      if(!work.empty())
      {
        const irep_idt &parent = work.back().first;
        low[parent] = std::min(low[parent], low[node]);
      }
      if(low[node] == index[node])
      {
        std::vector<irep_idt> component;
        irep_idt member;
        do
        {
          member = stack.back();
          stack.pop_back();
          on_stack.erase(member);
          component.push_back(member);
        } while(member != node);
        result.push_back(std::move(component));
      }
    }
  }
  return result;
}

summariest perf_compute_summaries(
  const goto_functionst &goto_functions,
  const namespacet &ns,
  const perf_type_factst &type_facts,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database)
{
  summariest summaries;
  // Functions without a body (or too large to analyse) are summarised by
  // the summary files, if they have one, under their name or under the
  // name of their body in a library that exports them as an alias (full
  // summary files have the latter; interface summary files the former).
  for(const auto &entry : goto_functions.function_map)
  {
    if(perf_analysed(entry.second))
      continue;
    if(const auto *summary = database.find(entry.first))
      summaries.emplace(entry.first, *summary);
    else if(
      const auto *alias = database.find(
        id2string(entry.first) + std::string{internal_alias_suffix}))
    {
      summaries.emplace(entry.first, *alias);
    }
    else if(
      const auto *prefixed = database.find(
        std::string{internal_alias_prefix} + id2string(entry.first)))
    {
      summaries.emplace(entry.first, *prefixed);
    }
  }

  // The call graph of the functions to be analysed.
  std::map<irep_idt, std::set<irep_idt>> callees;
  for(const auto &entry : goto_functions.function_map)
  {
    if(!perf_analysed(entry.second))
      continue;
    const std::string fingerprint = perf_fingerprint(entry.first, entry.second);
    if(const auto *summary = database.find(entry.first, fingerprint))
    {
      summaries.emplace(entry.first, *summary);
      continue;
    }
    std::set<irep_idt> &c = callees[entry.first];
    for(const auto &instruction : entry.second.body.instructions)
    {
      if(!instruction.is_function_call())
        continue;
      const irep_idt callee = perf_callee_name(instruction.call_function());
      if(!callee.empty())
        c.insert(callee);
      if(
        const auto targets =
          function_pointers.candidates(instruction.call_function(), ns))
      {
        c.insert(targets->begin(), targets->end());
      }
    }
    function_summaryt &summary = summaries[entry.first];
    summary.fingerprint = fingerprint;
    const auto &instructions = entry.second.body.instructions;
    if(!instructions.empty())
      summary.file = instructions.front().source_location().get_file();
  }

  // Bottom-up: the facts of a body are collected when the summaries of its
  // callees (outside its component) are known.
  summarisert summariser{goto_functions, ns, type_facts, summaries};
  for(const auto &component : components(callees))
  {
    bool recursive = component.size() > 1;
    for(const auto &member : component)
      recursive |= callees.at(member).count(member) != 0;
    summariser.component = {component.begin(), component.end()};
    std::map<irep_idt, perf_body_factst> facts;
    for(const auto &member : component)
    {
      function_contextt context{
        member,
        goto_functions.function_map.at(member),
        ns,
        summaries,
        type_facts};
      context.function_pointers = &function_pointers;
      facts.emplace(member, perf_body_facts(context));
    }
    const std::size_t rounds = recursive ? 4 : 1;
    bool changed = true;
    for(std::size_t round = 0; round < rounds && changed; ++round)
    {
      changed = false;
      for(const auto &member : component)
        changed |= summariser.summarise(member, facts.at(member));
    }
    if(recursive && changed)
    {
      // Not converged: give up on the effects of the component.
      for(const auto &member : component)
        summaries[member].effects.unknown = true;
    }
    // Consuming walks through the recursion (a printer whose functions call
    // each other and each append through a buffer that one of them drains):
    // the greatest fixpoint, from the assumption that every walk of a member
    // consumes the collection and every reset or decrease empties it.
    if(recursive)
    {
      for(const auto &member : component)
      {
        function_summaryt &s = summaries[member];
        s.consumed_paths = s.cost.paths;
        s.emptied_fields = s.reset_fields;
        s.emptied_fields.insert(s.shrunk_fields.begin(), s.shrunk_fields.end());
      }
      summariser.component_consumption = true;
      bool stable = false;
      for(std::size_t round = 0; round < 16 && !stable; ++round)
      {
        stable = true;
        for(const auto &member : component)
          stable &= !summariser.consume(member, facts.at(member));
      }
      summariser.component_consumption = false;
      if(!stable)
      {
        for(const auto &member : component)
        {
          summaries[member].consumed_paths.clear();
          summaries[member].emptied_fields.clear();
        }
      }
    }
    // The facts were collected before the summaries of the component were
    // known: lift the tail walks of its members through the calls between
    // them (a recursive descent parser searches in a function that the
    // loop of another member reaches through the recursion).
    for(std::size_t round = 0; recursive && round < 4; ++round)
    {
      bool tails_changed = false;
      for(const auto &member : component)
      {
        bool from_component = false;
        for(const auto &call : facts.at(member).calls)
        {
          for(const auto &target : call.targets)
          {
            from_component |= summariser.component.count(target) != 0 &&
                              !summaries[target].tail_walks.empty();
          }
        }
        if(!from_component)
          continue;
        function_contextt context{
          member,
          goto_functions.function_map.at(member),
          ns,
          summaries,
          type_facts};
        context.function_pointers = &function_pointers;
        auto walks = perf_own_tail_walks(context);
        if(walks != summaries[member].tail_walks)
        {
          summaries[member].tail_walks = std::move(walks);
          tails_changed = true;
        }
      }
      if(!tails_changed)
        break;
    }
  }

  // libxml2 and libxslt define their functions as `name__internal_alias`
  // and export `name` as an alias, which has no body in the goto program.
  const std::string suffix{internal_alias_suffix};
  std::vector<std::pair<irep_idt, function_summaryt>> aliases;
  for(const auto &entry : summaries)
  {
    const std::string &name = id2string(entry.first);
    if(
      name.size() > suffix.size() &&
      name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
    {
      const irep_idt alias = name.substr(0, name.size() - suffix.size());
      const auto function = goto_functions.function_map.find(alias);
      if(
        summaries.count(alias) == 0 &&
        (function == goto_functions.function_map.end() ||
         !function->second.body_available()))
      {
        aliases.emplace_back(alias, entry.second);
        // not written again; a summary read from a file keeps its library
        if(entry.second.from_model())
          aliases.back().second.source = perf_summary_sourcet::ALIAS;
      }
    }
  }
  summaries.insert(aliases.begin(), aliases.end());
  return summaries;
}
