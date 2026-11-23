/*******************************************************************\

Module: Local bounds of difference constraint programs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Local bounds of difference constraint programs

#include "local_bounds.h"

#include <util/graph.h>

#include "dcp_paths.h"

#include <algorithm>
#include <sstream>

namespace
{
/// A candidate member of a local bound set: a variable, or the constant 1
/// (represented by an empty optional).
using candidatet = std::optional<dcp_atomt>;

class local_bound_findert
{
public:
  local_bound_findert(const dcpt &dcp, const local_bound_optionst &options)
    : dcp(dcp), options(options), updates(dcp)
  {
  }

  local_bound_mappingt run();

private:
  const dcpt &dcp;
  const local_bound_optionst &options;
  const dcp_updatest updates;

  /// ξ(v) per variable, and ξ(1)
  std::map<candidatet, std::vector<bool>> xi;
  /// C(τ) per transition; only computed if path sensitive
  std::vector<std::vector<const dcp_patht *>> paths_through;
  dcp_path_sett cycles;
  dcp_path_sett entry_exit_paths;
  bool paths_complete = true;

  void compute_paths();
  bool is_path_sensitive_set(
    dcp_transitiont t,
    const std::vector<candidatet> &set) const;
  bool is_local_bound_set(dcp_transitiont t, const std::vector<candidatet> &set)
    const;
  bool search_sets(
    dcp_transitiont t,
    const std::vector<candidatet> &candidates,
    std::size_t k,
    std::size_t start,
    std::vector<candidatet> &current) const;

  /// per location: its strongly connected component in the graph of step 3
  std::vector<std::size_t> scc;
  /// whether transition \p u lies in the strongly connected component of
  /// the source of \p t
  bool in_scc_of(dcp_transitiont u, dcp_transitiont t) const;
};

void local_bound_findert::compute_paths()
{
  cycles = simple_cycles(dcp, options.max_paths);
  if(dcp.entry() != dcp.exit())
  {
    entry_exit_paths =
      simple_paths(dcp, dcp.entry(), dcp.exit(), options.max_paths);
  }
  paths_complete = cycles.complete && entry_exit_paths.complete;

  paths_through.assign(dcp.transitions().size(), {});
  for(const auto &path : cycles.paths)
  {
    for(const dcp_transitiont t : path)
      paths_through[t].push_back(&path);
  }
  for(const auto &path : entry_exit_paths.paths)
  {
    for(const dcp_transitiont t : path)
      paths_through[t].push_back(&path);
  }
}

/// Whether \p path decrements \p v: SumID(path)(v) < 0 ([T] Def. 35).
bool decrements_on_path(const dcpt &dcp, const dcp_patht &path, dcp_atomt v)
{
  const bound_exprt sum = sum_of_increments(dcp, path, v);
  const auto value = sum.constant_value();
  return value.has_value() && *value < 0;
}

bool local_bound_findert::is_path_sensitive_set(
  dcp_transitiont t,
  const std::vector<candidatet> &set) const
{
  if(!paths_complete)
    return false;

  const bool has_one =
    std::find(set.begin(), set.end(), candidatet{}) != set.end();
  for(const dcp_patht *path : paths_through[t])
  {
    const bool covered = std::any_of(
      set.begin(),
      set.end(),
      [&](const candidatet &c)
      { return c.has_value() && decrements_on_path(dcp, *path, *c); });
    if(covered)
      continue;

    // Every complete run executes exactly one simple entry-exit path (in
    // the decomposition of [T] Sect. 7.3), so the constant 1 covers them.
    const bool is_entry_exit = std::any_of(
      entry_exit_paths.paths.begin(),
      entry_exit_paths.paths.end(),
      [&](const dcp_patht &p) { return &p == path; });
    if(!(has_one && is_entry_exit))
      return false;
  }

  return true;
}

bool local_bound_findert::is_local_bound_set(
  dcp_transitiont t,
  const std::vector<candidatet> &set) const
{
  std::vector<bool> removed(dcp.transitions().size(), false);
  for(const candidatet &c : set)
  {
    const std::vector<bool> &x = xi.at(c);
    for(std::size_t i = 0; i < removed.size(); ++i)
      removed[i] = removed[i] || x[i];
  }

  // With complete runs only, the edge from the exit to the entry makes the
  // last execution of τ on a complete run be followed by a decrease ([T]
  // p. 63). For all runs, the constant 1 is added to the set instead
  // (local_bound_optionst::complete_runs_only), which accounts for the last
  // execution, so the edge is not needed: every segment of a run between two
  // executions of τ is a cycle of the DCP.
  if(transitions_on_cycles(dcp, removed, options.complete_runs_only)[t])
    return false;

  return !options.path_sensitive || is_path_sensitive_set(t, set);
}

bool local_bound_findert::search_sets(
  dcp_transitiont t,
  const std::vector<candidatet> &candidates,
  std::size_t k,
  std::size_t start,
  std::vector<candidatet> &current) const
{
  if(current.size() == k)
    return is_local_bound_set(t, current);

  for(std::size_t i = start; i < candidates.size(); ++i)
  {
    current.push_back(candidates[i]);
    if(search_sets(t, candidates, k, i + 1, current))
      return true;
    current.pop_back();
  }
  return false;
}

bool local_bound_findert::in_scc_of(dcp_transitiont u, dcp_transitiont t) const
{
  const auto &tu = dcp.transition(u);
  const auto &tt = dcp.transition(t);
  return scc[tu.source] == scc[tu.target] && scc[tu.source] == scc[tt.source];
}

local_bound_mappingt local_bound_findert::run()
{
  const std::size_t n = dcp.transitions().size();
  {
    grapht<graph_nodet<empty_edget>> graph;
    graph.resize(dcp.number_of_locations());
    for(const auto &transition : dcp.transitions())
      graph.add_edge(transition.source, transition.target);
    if(options.complete_runs_only)
      graph.add_edge(dcp.exit(), dcp.entry());
    graph.SCCs(scc);
  }
  const std::vector<bool> on_cycle =
    transitions_on_cycles(dcp, std::vector<bool>(n, false), false);

  std::vector<candidatet> candidates;
  for(const dcp_atomt v : dcp.variables())
  {
    std::vector<bool> x(n, false);
    for(const auto &d : updates.decrements(v))
      x[d.transition] = true;
    xi.emplace(v, std::move(x));
    candidates.emplace_back(v);
  }
  {
    std::vector<bool> x(n, false);
    for(dcp_transitiont t = 0; t < n; ++t)
      x[t] = !on_cycle[t];
    xi.emplace(candidatet{}, std::move(x));
    candidates.emplace_back();
  }

  if(options.path_sensitive)
    compute_paths();

  local_bound_mappingt result(n);
  for(dcp_transitiont t = 0; t < n; ++t)
  {
    // step 1
    if(!on_cycle[t])
    {
      result[t] = {local_boundt::of_expression(bound_exprt::constant(1))};
      continue;
    }

    // step 2
    std::optional<mp_integer> best_decrement;
    for(const dcp_atomt v : dcp.variables())
    {
      if(
        !xi.at(v)[t] ||
        (options.path_sensitive && !is_path_sensitive_set(t, {candidatet{v}})))
      {
        continue;
      }
      const mp_integer decrement =
        -dcp.transition(t).find_constraint(v)->offset;
      if(
        result[t].empty() ||
        (options.prefer_large_decrements && decrement > *best_decrement))
      {
        result[t] = {local_boundt::of_variable(v)};
        best_decrement = decrement;
      }
      if(!options.prefer_large_decrements)
        break;
    }
    if(!result[t].empty())
      continue;

    // step 3, with the candidates that decrease on a transition of the
    // strongly connected component of τ (others cannot break a cycle
    // through τ), at most max_set_candidates of them for sets of size > 1
    std::vector<candidatet> useful;
    for(const candidatet &c : candidates)
    {
      const std::vector<bool> &x = xi.at(c);
      for(dcp_transitiont u = 0; u < n; ++u)
      {
        if(x[u] && in_scc_of(u, t))
        {
          useful.push_back(c);
          break;
        }
      }
    }
    for(std::size_t k = 1; k <= options.max_set_size && result[t].empty(); ++k)
    {
      if(k > 1 && useful.size() > options.max_set_candidates)
        useful.resize(options.max_set_candidates);
      std::vector<candidatet> current;
      if(search_sets(t, useful, k, 0, current))
      {
        if(
          !options.complete_runs_only &&
          std::find(current.begin(), current.end(), candidatet{}) ==
            current.end())
        {
          current.emplace_back();
        }
        for(const candidatet &c : current)
        {
          result[t].push_back(
            c.has_value()
              ? local_boundt::of_variable(*c)
              : local_boundt::of_expression(bound_exprt::constant(1)));
        }
      }
    }

    // step 4
    if(result[t].empty())
      result[t] = {local_boundt::of_expression(bound_exprt::infinity())};
  }

  return result;
}
} // namespace

local_bound_mappingt
find_local_bounds(const dcpt &dcp, const local_bound_optionst &options)
{
  local_bound_findert finder{dcp, options};
  return finder.run();
}

std::string
local_bound_set_to_string(const dcpt &dcp, const local_bound_sett &set)
{
  std::ostringstream out;
  out << '{';
  bool first = true;
  for(const auto &b : set)
  {
    if(!first)
      out << ", ";
    first = false;
    if(b.is_variable())
      out << dcp.atom(*b.variable).name;
    else
      out << b.expression;
  }
  out << '}';
  return out.str();
}
