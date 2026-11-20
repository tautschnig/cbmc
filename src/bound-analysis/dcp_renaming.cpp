/*******************************************************************\

Module: Variable renaming of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Variable renaming of DCPs

#include "dcp_renaming.h"

#include <util/graph.h>

#include <algorithm>
#include <map>

dcp_renaming_resultt rename_variables(const dcpt &dcp)
{
  const std::vector<dcp_atomt> variables = dcp.variables();
  const std::size_t locations = dcp.number_of_locations();
  std::map<dcp_atomt, std::size_t> variable_index;
  for(std::size_t i = 0; i < variables.size(); ++i)
    variable_index[variables[i]] = i;

  // nodes of the variable flow graph: variable index * locations + location
  const auto node = [&](dcp_atomt v, dcp_locationt l)
  { return variable_index.at(v) * locations + l; };

  using grapht_ = grapht<graph_nodet<empty_edget>>;
  grapht_ flow_graph;
  for(std::size_t i = 0; i < variables.size() * locations; ++i)
    flow_graph.add_node();

  std::vector<bool> used(variables.size() * locations, false);
  for(const auto &transition : dcp.transitions())
  {
    for(const auto &c : transition.constraints)
    {
      const std::size_t to = node(c.lhs, transition.target);
      used[to] = true;
      if(dcp.is_variable(c.rhs))
      {
        const std::size_t from = node(c.rhs, transition.source);
        used[from] = true;
        flow_graph.add_edge(from, to);
      }
    }
  }

  std::vector<grapht_::node_indext> component;
  const std::size_t number_of_components = flow_graph.SCCs(component);

  // the used nodes of each component, ordered by variable, then location
  std::vector<std::vector<std::size_t>> members(number_of_components);
  for(std::size_t n = 0; n < used.size(); ++n)
  {
    if(used[n])
      members[component[n]].push_back(n);
  }

  for(const auto &nodes : members)
  {
    std::map<dcp_locationt, std::size_t> variable_at;
    for(const std::size_t n : nodes)
    {
      const auto entry = variable_at.emplace(n % locations, n / locations);
      if(!entry.second && entry.first->second != n / locations)
        return {dcp, false};
    }
  }

  // names of the fresh variables
  std::vector<std::size_t> components_of_variable(variables.size(), 0);
  for(const auto &nodes : members)
  {
    std::size_t previous = variables.size();
    for(const std::size_t n : nodes)
    {
      if(n / locations != previous)
        ++components_of_variable[n / locations];
      previous = n / locations;
    }
  }

  dcp_renaming_resultt result{dcpt{}, true};
  dcpt &renamed = result.dcp;
  for(dcp_locationt l = 0; l < locations; ++l)
    renamed.add_location(dcp.location_name(l));
  renamed.set_entry(dcp.entry());
  renamed.set_exit(dcp.exit());

  std::map<dcp_atomt, dcp_atomt> constant_map;
  for(dcp_atomt a = 0; a < dcp.number_of_atoms(); ++a)
  {
    const dcp_atom_infot &info = dcp.atom(a);
    if(info.kind == dcp_atom_infot::kindt::SYMBOLIC_CONSTANT)
      constant_map[a] = renamed.add_symbolic_constant(info.name);
    else if(info.kind == dcp_atom_infot::kindt::LITERAL)
      constant_map[a] = renamed.literal(info.value);
  }

  // create the fresh variables in the order of the first node of their
  // component
  std::vector<std::pair<std::size_t, std::size_t>> first_nodes;
  for(std::size_t i = 0; i < members.size(); ++i)
  {
    if(!members[i].empty())
      first_nodes.emplace_back(members[i].front(), i);
  }
  std::sort(first_nodes.begin(), first_nodes.end());

  std::vector<dcp_atomt> fresh(number_of_components);
  for(const auto &first : first_nodes)
  {
    const std::vector<std::size_t> &nodes = members[first.second];
    const std::size_t v = first.first / locations;
    const bool single_variable = std::all_of(
      nodes.begin(),
      nodes.end(),
      [&](std::size_t n) { return n / locations == v; });
    const irep_idt &original = dcp.atom(variables[v]).name;
    const irep_idt name =
      single_variable && components_of_variable[v] == 1
        ? original
        : irep_idt{
            id2string(original) + "@" +
            id2string(dcp.location_name(first.first % locations))};
    fresh[first.second] = renamed.add_variable(name);
  }

  const auto rename = [&](dcp_atomt a, dcp_locationt l)
  {
    if(!dcp.is_variable(a))
      return constant_map.at(a);
    return fresh[component[node(a, l)]];
  };

  for(const auto &transition : dcp.transitions())
  {
    std::vector<difference_constraintt> constraints;
    for(const auto &c : transition.constraints)
    {
      std::optional<dcp_atomt> symbolic_offset;
      if(c.symbolic_offset.has_value())
        symbolic_offset = constant_map.at(*c.symbolic_offset);
      constraints.push_back(
        {rename(c.lhs, transition.target),
         rename(c.rhs, transition.source),
         c.offset,
         symbolic_offset});
    }
    renamed.add_transition(
      transition.name,
      transition.source,
      transition.target,
      std::move(constraints));
  }

  return result;
}
