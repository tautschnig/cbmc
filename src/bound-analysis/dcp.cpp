/*******************************************************************\

Module: Difference constraint programs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Difference constraint programs

#include "dcp.h"

#include <util/invariant.h>

#include <ostream>
#include <sstream>

const difference_constraintt *
dcp_transition_infot::find_constraint(dcp_atomt variable) const
{
  for(const auto &constraint : constraints)
  {
    if(constraint.lhs == variable)
      return &constraint;
  }
  return nullptr;
}

dcp_locationt dcpt::add_location(const irep_idt &name)
{
  PRECONDITION(!name.empty());
  const auto entry = location_index.emplace(name, location_names.size());
  if(entry.second)
  {
    location_names.push_back(name);
    outgoing_transitions.emplace_back();
    incoming_transitions.emplace_back();
  }
  return entry.first->second;
}

std::optional<dcp_locationt> dcpt::find_location(const irep_idt &name) const
{
  const auto it = location_index.find(name);
  if(it == location_index.end())
    return {};
  return it->second;
}

dcp_atomt dcpt::add_atom(dcp_atom_infot info)
{
  PRECONDITION(!info.name.empty());
  const bool inserted = atom_index.emplace(info.name, atoms.size()).second;
  PRECONDITION(inserted);
  atoms.push_back(std::move(info));
  return atoms.size() - 1;
}

dcp_atomt dcpt::add_variable(const irep_idt &name)
{
  return add_atom({dcp_atom_infot::kindt::VARIABLE, name, mp_integer{0}});
}

dcp_atomt dcpt::add_symbolic_constant(const irep_idt &name)
{
  return add_atom(
    {dcp_atom_infot::kindt::SYMBOLIC_CONSTANT, name, mp_integer{0}});
}

dcp_atomt dcpt::literal(const mp_integer &value)
{
  PRECONDITION(value >= 0);
  const irep_idt name = integer2string(value);
  if(const auto existing = find_atom(name))
  {
    INVARIANT(
      atoms[*existing].kind == dcp_atom_infot::kindt::LITERAL,
      "only literals have numeric names");
    return *existing;
  }
  return add_atom({dcp_atom_infot::kindt::LITERAL, name, value});
}

std::optional<dcp_atomt> dcpt::find_atom(const irep_idt &name) const
{
  const auto it = atom_index.find(name);
  if(it == atom_index.end())
    return {};
  return it->second;
}

dcp_transitiont dcpt::add_transition(
  const irep_idt &name,
  dcp_locationt source,
  dcp_locationt target,
  std::vector<difference_constraintt> constraints)
{
  PRECONDITION(source < location_names.size());
  PRECONDITION(target < location_names.size());
  for(const auto &constraint : constraints)
  {
    PRECONDITION(constraint.lhs < atoms.size());
    PRECONDITION(constraint.rhs < atoms.size());
    PRECONDITION(is_variable(constraint.lhs));
    if(constraint.symbolic_offset.has_value())
    {
      PRECONDITION(*constraint.symbolic_offset < atoms.size());
      PRECONDITION(
        atoms[*constraint.symbolic_offset].kind ==
        dcp_atom_infot::kindt::SYMBOLIC_CONSTANT);
      PRECONDITION(constraint.offset == 0);
    }
  }

  const dcp_transitiont t = transition_infos.size();
  const bool inserted = transition_index.emplace(name, t).second;
  PRECONDITION(inserted);
  transition_infos.push_back({name, source, target, std::move(constraints)});
  outgoing_transitions[source].push_back(t);
  incoming_transitions[target].push_back(t);
  return t;
}

std::optional<dcp_transitiont> dcpt::find_transition(const irep_idt &name) const
{
  const auto it = transition_index.find(name);
  if(it == transition_index.end())
    return {};
  return it->second;
}

std::vector<dcp_atomt> dcpt::variables() const
{
  std::vector<dcp_atomt> result;
  for(dcp_atomt a = 0; a < atoms.size(); ++a)
  {
    if(atoms[a].is_variable())
      result.push_back(a);
  }
  return result;
}

bound_exprt dcpt::atom_expr(dcp_atomt a) const
{
  const dcp_atom_infot &info = atoms.at(a);
  if(info.kind == dcp_atom_infot::kindt::LITERAL)
    return bound_exprt::constant(info.value);
  return bound_exprt::symbol(info.name);
}

std::set<dcp_atomt> dcpt::defined_at(dcp_locationt location) const
{
  std::set<dcp_atomt> result;
  bool first = true;
  for(const dcp_transitiont t : incoming(location))
  {
    std::set<dcp_atomt> constrained;
    for(const auto &constraint : transition_infos[t].constraints)
      constrained.insert(constraint.lhs);

    if(first)
      result = std::move(constrained);
    else
    {
      std::set<dcp_atomt> intersection;
      for(const dcp_atomt a : result)
      {
        if(constrained.count(a) != 0)
          intersection.insert(a);
      }
      result = std::move(intersection);
    }
    first = false;
  }

  for(dcp_atomt a = 0; a < atoms.size(); ++a)
  {
    if(!atoms[a].is_variable())
      result.insert(a);
  }

  return result;
}

std::set<dcp_atomt> dcpt::used_at(dcp_locationt location) const
{
  std::set<dcp_atomt> result;
  for(const dcp_transitiont t : outgoing(location))
  {
    for(const auto &constraint : transition_infos[t].constraints)
    {
      result.insert(constraint.rhs);
      if(constraint.symbolic_offset.has_value())
        result.insert(*constraint.symbolic_offset);
    }
  }
  return result;
}

std::vector<std::string> dcpt::check_well_formed() const
{
  std::vector<std::string> errors;

  if(!entry_location.has_value())
    errors.push_back("no entry location");
  if(!exit_location.has_value())
    errors.push_back("no exit location");
  if(!errors.empty())
    return errors;

  if(!incoming(entry()).empty())
  {
    errors.push_back(
      "entry location " + id2string(location_name(entry())) +
      " has incoming transitions");
  }

  // fan-in freedom, [T] Def. 4
  for(const auto &transition : transition_infos)
  {
    std::set<dcp_atomt> constrained;
    for(const auto &constraint : transition.constraints)
    {
      if(!constrained.insert(constraint.lhs).second)
      {
        errors.push_back(
          "transition " + id2string(transition.name) +
          " has several constraints for " +
          id2string(atoms[constraint.lhs].name));
      }
    }
  }

  // well-definedness, [T] Def. 6
  for(dcp_locationt l = 0; l < location_names.size(); ++l)
  {
    const std::set<dcp_atomt> defined = defined_at(l);
    for(const dcp_atomt a : used_at(l))
    {
      if(defined.count(a) == 0)
      {
        errors.push_back(
          id2string(atoms[a].name) + " is used but not defined at " +
          id2string(location_names[l]));
      }
    }
  }

  return errors;
}

std::string dcpt::to_string(const difference_constraintt &constraint) const
{
  std::ostringstream out;
  out << atoms.at(constraint.lhs).name
      << "' <= " << atoms.at(constraint.rhs).name;
  if(constraint.symbolic_offset.has_value())
    out << " + " << atoms.at(*constraint.symbolic_offset).name;
  else if(constraint.offset > 0)
    out << " + " << constraint.offset;
  else if(constraint.offset < 0)
    out << " - " << -constraint.offset;
  return out.str();
}

/// Prints the names of all atoms of kind \p kind, as a declaration.
static void output_declaration(
  std::ostream &out,
  const char *keyword,
  const std::vector<irep_idt> &names)
{
  if(names.empty())
    return;
  out << keyword;
  for(const auto &name : names)
    out << ' ' << name;
  out << '\n';
}

void dcpt::output(std::ostream &out) const
{
  std::vector<irep_idt> variable_names, constant_names;
  for(const auto &info : atoms)
  {
    if(info.kind == dcp_atom_infot::kindt::VARIABLE)
      variable_names.push_back(info.name);
    else if(info.kind == dcp_atom_infot::kindt::SYMBOLIC_CONSTANT)
      constant_names.push_back(info.name);
  }
  output_declaration(out, "var", variable_names);
  output_declaration(out, "const", constant_names);
  if(entry_location.has_value())
    out << "entry " << location_names[*entry_location] << '\n';
  if(exit_location.has_value())
    out << "exit " << location_names[*exit_location] << '\n';

  for(const auto &transition : transition_infos)
  {
    out << transition.name << ": " << location_names[transition.source]
        << " -> " << location_names[transition.target] << " {";
    bool first = true;
    for(const auto &constraint : transition.constraints)
    {
      out << (first ? " " : ", ") << to_string(constraint);
      first = false;
    }
    out << (first ? "}" : " }") << '\n';
  }
}

dcp_updatest::dcp_updatest(const dcpt &dcp)
  : dcp(dcp),
    reset_map(dcp.number_of_atoms()),
    increment_map(dcp.number_of_atoms()),
    decrement_map(dcp.number_of_atoms())
{
  for(dcp_transitiont t = 0; t < dcp.transitions().size(); ++t)
  {
    for(const auto &c : dcp.transition(t).constraints)
    {
      const dcp_updatet update{t, c.rhs, c.offset, c.symbolic_offset};
      if(c.rhs != c.lhs)
        reset_map[c.lhs].push_back(update);
      else if(c.symbolic_offset.has_value() || c.offset > 0)
        increment_map[c.lhs].push_back(update);
      else if(c.offset < 0)
        decrement_map[c.lhs].push_back(update);
      // v' <= v + 0 is neither a reset, nor an increment, nor a decrement
    }
  }
}

bound_exprt dcp_updatest::offset_expr(const dcp_updatet &update) const
{
  if(update.symbolic_offset.has_value())
    return dcp.atom_expr(*update.symbolic_offset);
  return bound_exprt::constant(update.offset);
}
