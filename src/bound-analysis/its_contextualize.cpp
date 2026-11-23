/*******************************************************************\

Module: Contextualization of integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Contextualization of integer transition systems

#include "its_contextualize.h"

#include <util/graph.h>

#include "its_solver.h"

#include <algorithm>
#include <map>

/// Whether \p first followed by \p second may be feasible: the guard and
/// the side conditions of \p first, conjoined with those of \p second over
/// the post-state of \p first, are satisfiable. Constraints of \p second
/// that mention temporaries are dropped (the temporaries of both
/// transitions are unrelated), which only weakens the check.
static bool feasible(
  const itst &its,
  const its_transition_infot &first,
  const its_transition_infot &second,
  its_solvert &solver)
{
  its_conjunctiont conjunction = first.guard;
  for(const auto &side : first.side_conditions)
    conjunction.add(side.constraint);

  const auto mentions_temporary = [&its](const its_constraintt &c)
  {
    const std::set<its_vart> vars = c.lhs().variables();
    return std::any_of(
      vars.begin(),
      vars.end(),
      [&its](its_vart v) { return its.variable(v).is_temporary(); });
  };

  std::vector<its_constraintt> next = second.guard.constraints();
  for(const auto &side : second.side_conditions)
    next.push_back(side.constraint);
  for(const auto &c : next)
  {
    if(mentions_temporary(c))
      continue;
    if(!conjunction.add(c.substitute(first.update)))
      return false;
  }
  return solver.check(conjunction, {}) != its_solvert::resultt::UNSATISFIABLE;
}

std::optional<contextualized_itst>
contextualize(const itst &its, its_solvert &solver, std::size_t max_transitions)
{
  PRECONDITION(its.exit().has_value());
  const its_locationt entry = its.entry();
  const its_locationt exit = *its.exit();
  const std::size_t locations = its.locations().size();

  std::vector<std::vector<its_transitiont>> incoming(locations);
  std::vector<std::vector<its_transitiont>> outgoing(locations);
  for(its_transitiont t = 0; t < its.transitions().size(); ++t)
  {
    incoming[its.transition(t).target].push_back(t);
    outgoing[its.transition(t).source].push_back(t);
  }

  // only locations on a cycle are split: elsewhere, the context does not
  // help to bound loops
  std::vector<bool> cyclic(locations, false);
  {
    grapht<graph_nodet<empty_edget>> graph;
    graph.resize(locations);
    for(const auto &t : its.transitions())
      graph.add_edge(t.source, t.target);
    std::vector<std::size_t> scc;
    graph.SCCs(scc);
    for(const auto &t : its.transitions())
    {
      if(scc[t.source] == scc[t.target])
        cyclic[t.source] = true;
    }
  }
  const auto is_split = [&](its_locationt l)
  { return cyclic[l] && l != entry && l != exit; };

  std::size_t candidates = 0;
  for(its_locationt l = 0; l < locations; ++l)
  {
    candidates += is_split(l) ? incoming[l].size() * outgoing[l].size()
                              : outgoing[l].size();
  }
  if(candidates > max_transitions)
    return {};

  contextualized_itst result;
  itst &refined = result.its;
  refined.function = its.function;
  for(const auto &info : its.variables())
    refined.add_variable(info);

  // the entry and exit are kept; every other location on a cycle is split
  // by its incoming transitions
  const its_transitiont unsplit = its.transitions().size();
  std::map<std::pair<its_locationt, its_transitiont>, its_locationt> split;
  const its_locationt new_entry = refined.add_location(its.location(entry));
  result.location_origin.push_back(entry);
  refined.set_entry(new_entry);
  const its_locationt new_exit = refined.add_location(its.location(exit));
  result.location_origin.push_back(exit);
  refined.set_exit(new_exit);
  refined.location(new_entry).loops.clear();
  refined.location(new_exit).loops.clear();
  split.emplace(std::make_pair(entry, unsplit), new_entry);
  split.emplace(std::make_pair(exit, unsplit), new_exit);
  for(its_locationt l = 0; l < locations; ++l)
  {
    if(l == entry || l == exit)
      continue;
    if(!is_split(l))
    {
      its_location_infot info = its.location(l);
      info.loops.clear();
      split.emplace(std::make_pair(l, unsplit), refined.add_location(info));
      result.location_origin.push_back(l);
      continue;
    }
    for(const its_transitiont t : incoming[l])
    {
      its_location_infot info = its.location(l);
      info.name = id2string(info.name) + ".t" + std::to_string(t);
      info.loops.clear();
      split.emplace(std::make_pair(l, t), refined.add_location(info));
      result.location_origin.push_back(l);
    }
  }

  const auto target_of = [&](its_transitiont t)
  {
    const its_locationt target = its.transition(t).target;
    return split.at({target, is_split(target) ? t : unsplit});
  };

  for(its_transitiont t = 0; t < its.transitions().size(); ++t)
  {
    const its_transition_infot &transition = its.transition(t);
    if(!is_split(transition.source))
    {
      its_transition_infot copy = transition;
      copy.source = split.at({transition.source, unsplit});
      copy.target = target_of(t);
      refined.add_transition(std::move(copy));
      result.transition_origin.push_back(t);
      continue;
    }
    for(const its_transitiont before : incoming[transition.source])
    {
      if(!feasible(its, its.transition(before), transition, solver))
        continue;
      its_transition_infot copy = transition;
      copy.source = split.at({transition.source, before});
      copy.target = target_of(t);
      refined.add_transition(std::move(copy));
      result.transition_origin.push_back(t);
    }
  }

  // transitions whose source cannot be reached (all pairs into it were
  // infeasible) are dropped; locations are kept
  std::vector<bool> reachable(refined.locations().size(), false);
  reachable[new_entry] = true;
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &t : refined.transitions())
    {
      if(reachable[t.source] && !reachable[t.target])
      {
        reachable[t.target] = true;
        changed = true;
      }
    }
  }
  contextualized_itst pruned;
  pruned.its.function = refined.function;
  for(const auto &info : refined.variables())
    pruned.its.add_variable(info);
  for(const auto &info : refined.locations())
    pruned.its.add_location(info);
  pruned.its.set_entry(new_entry);
  pruned.its.set_exit(new_exit);
  pruned.location_origin = result.location_origin;
  for(its_transitiont t = 0; t < refined.transitions().size(); ++t)
  {
    if(reachable[refined.transition(t).source])
    {
      pruned.its.add_transition(refined.transition(t));
      pruned.transition_origin.push_back(result.transition_origin[t]);
    }
  }
  return pruned;
}
