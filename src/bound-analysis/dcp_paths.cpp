/*******************************************************************\

Module: Paths and strongly connected components of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Paths and strongly connected components of DCPs

#include "dcp_paths.h"

#include <util/graph.h>

#include <set>

namespace
{
/// Depth-first enumeration of paths whose prefix (without the last
/// location) is acyclic.
class path_enumeratort
{
public:
  path_enumeratort(
    const dcpt &dcp,
    dcp_locationt target,
    std::size_t limit,
    bool acyclic,
    std::size_t min_location)
    : dcp(dcp),
      target(target),
      limit(limit),
      acyclic(acyclic),
      min_location(min_location),
      visited(dcp.number_of_locations(), false)
  {
  }

  dcp_path_sett run(dcp_locationt from)
  {
    visited[from] = true;
    visit(from);
    return std::move(result);
  }

private:
  const dcpt &dcp;
  const dcp_locationt target;
  const std::size_t limit;
  /// Whether the last location must not repeat an earlier one (S_a)
  const bool acyclic;
  /// Locations below this index are not visited (cycle enumeration)
  const std::size_t min_location;
  std::vector<bool> visited;
  dcp_patht current;
  dcp_path_sett result;

  void visit(dcp_locationt location)
  {
    for(const dcp_transitiont t : dcp.outgoing(location))
    {
      if(!result.complete)
        return;

      const dcp_locationt next = dcp.transition(t).target;
      if(next < min_location)
        continue;

      current.push_back(t);
      if(next == target && (!acyclic || !visited[next]))
      {
        if(result.paths.size() >= limit)
          result.complete = false;
        else
          result.paths.push_back(current);
      }
      if(!visited[next] && !(acyclic && next == target))
      {
        visited[next] = true;
        visit(next);
        visited[next] = false;
      }
      current.pop_back();
    }
  }
};
} // namespace

dcp_path_sett simple_cycles(const dcpt &dcp, std::size_t limit)
{
  dcp_path_sett result;
  for(dcp_locationt l = 0; l < dcp.number_of_locations(); ++l)
  {
    path_enumeratort enumerator{dcp, l, limit - result.paths.size(), false, l};
    dcp_path_sett cycles = enumerator.run(l);
    result.paths.insert(
      result.paths.end(), cycles.paths.begin(), cycles.paths.end());
    if(!cycles.complete)
    {
      result.complete = false;
      break;
    }
  }
  return result;
}

dcp_path_sett simple_paths(
  const dcpt &dcp,
  dcp_locationt from,
  dcp_locationt to,
  std::size_t limit)
{
  PRECONDITION(from != to);
  path_enumeratort enumerator{dcp, to, limit, false, 0};
  return enumerator.run(from);
}

dcp_path_sett acyclic_paths(
  const dcpt &dcp,
  dcp_locationt from,
  dcp_locationt to,
  std::size_t limit)
{
  if(from == to)
    return {};
  path_enumeratort enumerator{dcp, to, limit, true, 0};
  return enumerator.run(from);
}

std::vector<bool> transitions_on_cycles(
  const dcpt &dcp,
  const std::vector<bool> &removed,
  bool add_exit_to_entry)
{
  PRECONDITION(removed.size() == dcp.transitions().size());

  grapht<graph_nodet<empty_edget>> graph;
  for(dcp_locationt l = 0; l < dcp.number_of_locations(); ++l)
    graph.add_node();
  for(dcp_transitiont t = 0; t < removed.size(); ++t)
  {
    if(!removed[t])
      graph.add_edge(dcp.transition(t).source, dcp.transition(t).target);
  }
  if(add_exit_to_entry)
    graph.add_edge(dcp.exit(), dcp.entry());

  std::vector<grapht<graph_nodet<empty_edget>>::node_indext> component;
  graph.SCCs(component);

  std::vector<bool> result(removed.size(), false);
  for(dcp_transitiont t = 0; t < removed.size(); ++t)
  {
    const auto &info = dcp.transition(t);
    // a self loop is a cycle; otherwise source and target must be in the
    // same component
    result[t] =
      !removed[t] && (info.source == info.target ||
                      component[info.source] == component[info.target]);
  }
  return result;
}

bool is_reachable(
  const dcpt &dcp,
  dcp_locationt from,
  dcp_locationt to,
  const std::vector<bool> &removed)
{
  PRECONDITION(removed.size() == dcp.transitions().size());
  std::vector<bool> seen(dcp.number_of_locations(), false);
  std::vector<dcp_locationt> work{from};
  seen[from] = true;
  while(!work.empty())
  {
    const dcp_locationt l = work.back();
    work.pop_back();
    if(l == to)
      return true;
    for(const dcp_transitiont t : dcp.outgoing(l))
    {
      const dcp_locationt next = dcp.transition(t).target;
      if(!removed[t] && !seen[next])
      {
        seen[next] = true;
        work.push_back(next);
      }
    }
  }
  return false;
}

bound_exprt
sum_of_increments(const dcpt &dcp, const dcp_patht &path, dcp_atomt v)
{
  bound_exprt sum;
  const std::set<dcp_transitiont> transitions{path.begin(), path.end()};
  for(const dcp_transitiont t : transitions)
  {
    const difference_constraintt *c = dcp.transition(t).find_constraint(v);
    if(c == nullptr || c->rhs != v)
      continue;
    if(c->symbolic_offset.has_value())
      sum += dcp.atom_expr(*c->symbolic_offset);
    else
      sum += bound_exprt::constant(c->offset);
  }
  return sum;
}
