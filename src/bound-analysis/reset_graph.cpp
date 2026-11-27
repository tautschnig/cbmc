/*******************************************************************\

Module: Reset graphs and reset chains of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Reset graphs and reset chains of DCPs

#include "reset_graph.h"

#include "dcp_paths.h"

#include <functional>
#include <numeric>

reset_grapht::reset_grapht(const dcpt &dcp)
  : incoming(dcp.number_of_atoms()),
    outgoing(dcp.number_of_atoms()),
    is_variable(dcp.number_of_atoms(), false)
{
  const dcp_updatest updates{dcp};
  for(dcp_atomt a = 0; a < dcp.number_of_atoms(); ++a)
  {
    is_variable[a] = dcp.is_variable(a);
    if(!is_variable[a])
      continue;
    for(const auto &r : updates.resets(a))
    {
      const reset_edget edge{
        r.atom, r.transition, r.offset, r.symbolic_offset, a};
      incoming[a].push_back(edge);
      outgoing[r.atom].push_back(edge);
    }
  }

  // cycle detection by depth-first search: 0 unvisited, 1 on stack, 2 done
  std::vector<int> state(incoming.size(), 0);
  std::function<void(dcp_atomt)> visit = [&](dcp_atomt a)
  {
    state[a] = 1;
    for(const auto &edge : outgoing[a])
    {
      if(state[edge.to] == 1)
        acyclic = false;
      else if(state[edge.to] == 0)
        visit(edge.to);
    }
    state[a] = 2;
  };
  for(dcp_atomt a = 0; a < incoming.size(); ++a)
  {
    if(state[a] == 0)
      visit(a);
  }
}

bool reset_grapht::is_forest() const
{
  // union-find over the variables; an edge between two variables already
  // connected (including parallel edges and self loops) closes a cycle
  std::vector<std::size_t> parent(incoming.size());
  std::iota(parent.begin(), parent.end(), 0);
  std::function<std::size_t(std::size_t)> find = [&](std::size_t x)
  { return parent[x] == x ? x : (parent[x] = find(parent[x])); };

  for(dcp_atomt a = 0; a < incoming.size(); ++a)
  {
    for(const auto &edge : incoming[a])
    {
      if(!is_variable[edge.from])
        continue;
      const std::size_t r1 = find(edge.from);
      const std::size_t r2 = find(edge.to);
      if(r1 == r2)
        return false;
      parent[r1] = r2;
    }
  }
  return true;
}

std::size_t reset_grapht::number_of_paths(dcp_atomt from, dcp_atomt to) const
{
  PRECONDITION(acyclic);
  std::vector<std::optional<std::size_t>> memo(incoming.size());
  std::function<std::size_t(dcp_atomt)> count = [&](dcp_atomt a)
  {
    if(a == to)
      return std::size_t{1};
    if(memo[a].has_value())
      return *memo[a];
    std::size_t result = 0;
    for(const auto &edge : outgoing[a])
      result = std::min(std::size_t{2}, result + count(edge.to));
    memo[a] = result;
    return result;
  };
  return count(from);
}

bound_exprt reset_chaint::offset(const dcpt &dcp) const
{
  bound_exprt result;
  for(const auto &edge : edges)
  {
    if(edge.symbolic_offset.has_value())
      result += dcp.atom_expr(*edge.symbolic_offset);
    else
      result += bound_exprt::constant(edge.offset);
  }
  return result;
}

std::set<dcp_transitiont> reset_chaint::transitions() const
{
  std::set<dcp_transitiont> result;
  for(const auto &edge : edges)
    result.insert(edge.transition);
  return result;
}

std::set<dcp_atomt> reset_chaint::atoms() const
{
  std::set<dcp_atomt> result;
  for(const auto &edge : edges)
    result.insert(edge.to);
  return result;
}

bool is_soundly_extensible(
  const dcpt &dcp,
  const dcp_updatest &updates,
  const reset_chaint &chain)
{
  const dcp_atomt a_n = chain.in();
  if(!dcp.is_variable(a_n))
    return false;

  std::vector<bool> removed(dcp.transitions().size(), false);
  for(const auto &r : updates.resets(a_n))
    removed[r.transition] = true;

  const dcp_locationt from =
    dcp.transition(chain.edges.back().transition).target;
  const dcp_locationt to =
    dcp.transition(chain.edges.front().transition).source;
  return !is_reachable(dcp, from, to, removed);
}

std::vector<reset_chaint> optimal_reset_chains(
  const dcpt &dcp,
  const dcp_updatest &updates,
  const reset_grapht &graph,
  dcp_atomt v,
  std::size_t limit,
  bool *complete)
{
  PRECONDITION(graph.is_dag());
  PRECONDITION(dcp.is_variable(v));

  if(complete != nullptr)
    *complete = true;
  std::vector<reset_chaint> result;
  std::vector<reset_chaint> work;
  for(const auto &edge : graph.edges_into(v))
    work.push_back(reset_chaint{{edge}});

  while(!work.empty())
  {
    if(result.size() + work.size() > limit)
    {
      if(complete != nullptr)
        *complete = false;
      break;
    }

    reset_chaint chain = std::move(work.back());
    work.pop_back();

    // Soundness of an extension does not depend on the edge it is extended
    // by, so either all extensions are sound or none is.
    const auto &extensions = graph.edges_into(chain.in());
    if(extensions.empty() || !is_soundly_extensible(dcp, updates, chain))
    {
      result.push_back(std::move(chain));
      continue;
    }

    for(const auto &edge : extensions)
    {
      reset_chaint extended;
      extended.edges.reserve(chain.edges.size() + 1);
      extended.edges.push_back(edge);
      extended.edges.insert(
        extended.edges.end(), chain.edges.begin(), chain.edges.end());
      work.push_back(std::move(extended));
    }
  }

  return result;
}
