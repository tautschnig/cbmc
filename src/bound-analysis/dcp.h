/*******************************************************************\

Module: Difference constraint programs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Difference constraint programs (DCPs), the abstract program model of the
/// bound analysis of Sinn, "Automated Complexity Analysis for Imperative
/// Programs", PhD thesis, TU Wien, 2016 ([T]), Defs. 2-6 on pp. 28-29.
///
/// A DCP is a directed graph of locations with an entry and an exit
/// location. Every transition is labelled with a set of difference
/// constraints `x' <= y + c`, where x is a variable, y an atom (a variable
/// or a symbolic constant) and c an integer. All atoms take values in the
/// natural numbers; symbolic constants do not change. A variable without a
/// constraint on a transition may take any value after it.
///
/// Extension: symbolic increments `x' <= y + s` with s a symbolic constant
/// ([T] Def. 44, p. 94).
///
/// Design note: this data structure is meant to be produced by the
/// abstraction of a program, and later by the abstraction of a shared
/// integer transition system (ITS). Locations and transitions carry names so
/// that results can be mapped back to the transitions they were derived
/// from; the DCP holds no reference to its origin.

#ifndef CPROVER_BOUND_ANALYSIS_DCP_H
#define CPROVER_BOUND_ANALYSIS_DCP_H

#include <util/invariant.h>
#include <util/irep.h>
#include <util/mp_arith.h>

#include "bound_expr.h"

#include <iosfwd>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

/// Index of a location of a dcpt.
using dcp_locationt = std::size_t;
/// Index of an atom (variable or constant) of a dcpt.
using dcp_atomt = std::size_t;
/// Index of a transition of a dcpt.
using dcp_transitiont = std::size_t;

/// An atom of a DCP ([T] Def. 2).
struct dcp_atom_infot
{
  enum class kindt
  {
    /// A variable, element of V
    VARIABLE,
    /// A named symbolic constant, element of C
    SYMBOLIC_CONSTANT,
    /// A natural-number literal; also an element of C (e.g. [0] in [T])
    LITERAL
  };

  kindt kind;
  /// The name; for literals the decimal representation of the value
  irep_idt name;
  /// The value of a literal
  mp_integer value;

  bool is_variable() const
  {
    return kind == kindt::VARIABLE;
  }
};

/// A difference constraint `lhs' <= rhs + offset` ([T] Def. 3), or a
/// constraint with symbolic increment `lhs' <= rhs + symbolic_offset`
/// ([T] Def. 44). If symbolic_offset is set, offset is 0.
struct difference_constraintt
{
  /// The variable constrained in the post-state
  dcp_atomt lhs;
  /// The atom in the pre-state
  dcp_atomt rhs;
  /// The integer offset
  mp_integer offset;
  /// A symbolic constant used as increment
  std::optional<dcp_atomt> symbolic_offset;
};

/// A transition `source -u-> target` of a DCP.
struct dcp_transition_infot
{
  irep_idt name;
  dcp_locationt source;
  dcp_locationt target;
  std::vector<difference_constraintt> constraints;

  /// \return the first constraint whose left-hand side is \p variable, or
  ///   nullptr
  const difference_constraintt *find_constraint(dcp_atomt variable) const;
};

/// A difference constraint program.
class dcpt
{
public:
  /// Adds a location, or returns the existing location of that name.
  dcp_locationt add_location(const irep_idt &name);

  /// \return the location named \p name, if any
  std::optional<dcp_locationt> find_location(const irep_idt &name) const;

  /// Adds a variable; the name must not be in use by another atom.
  dcp_atomt add_variable(const irep_idt &name);

  /// Adds a symbolic constant; the name must not be in use by another atom.
  dcp_atomt add_symbolic_constant(const irep_idt &name);

  /// \param value: a natural number
  /// \return the literal atom for \p value, added if not yet present
  dcp_atomt literal(const mp_integer &value);

  /// \return the atom named \p name, if any
  std::optional<dcp_atomt> find_atom(const irep_idt &name) const;

  /// Adds a transition. Each constraint must have a variable on its
  /// left-hand side and, if it has a symbolic offset, a symbolic constant
  /// (not a literal) there and integer offset 0.
  dcp_transitiont add_transition(
    const irep_idt &name,
    dcp_locationt source,
    dcp_locationt target,
    std::vector<difference_constraintt> constraints);

  /// \return the transition named \p name, if any
  std::optional<dcp_transitiont> find_transition(const irep_idt &name) const;

  void set_entry(dcp_locationt location)
  {
    PRECONDITION(location < location_names.size());
    entry_location = location;
  }

  void set_exit(dcp_locationt location)
  {
    PRECONDITION(location < location_names.size());
    exit_location = location;
  }

  dcp_locationt entry() const
  {
    PRECONDITION(entry_location.has_value());
    return *entry_location;
  }

  dcp_locationt exit() const
  {
    PRECONDITION(exit_location.has_value());
    return *exit_location;
  }

  std::size_t number_of_locations() const
  {
    return location_names.size();
  }

  const irep_idt &location_name(dcp_locationt location) const
  {
    return location_names.at(location);
  }

  std::size_t number_of_atoms() const
  {
    return atoms.size();
  }

  const dcp_atom_infot &atom(dcp_atomt a) const
  {
    return atoms.at(a);
  }

  bool is_variable(dcp_atomt a) const
  {
    return atoms.at(a).is_variable();
  }

  /// \return all variables, in the order they were added
  std::vector<dcp_atomt> variables() const;

  const std::vector<dcp_transition_infot> &transitions() const
  {
    return transition_infos;
  }

  const dcp_transition_infot &transition(dcp_transitiont t) const
  {
    return transition_infos.at(t);
  }

  /// \return the transitions leaving \p location
  const std::vector<dcp_transitiont> &outgoing(dcp_locationt location) const
  {
    return outgoing_transitions.at(location);
  }

  /// \return the transitions entering \p location
  const std::vector<dcp_transitiont> &incoming(dcp_locationt location) const
  {
    return incoming_transitions.at(location);
  }

  /// The value of a constant atom as a bound expression: a symbol for a
  /// symbolic constant, the number for a literal. Variables are rendered
  /// as symbols of their name (used for printing local bounds only).
  bound_exprt atom_expr(dcp_atomt a) const;

  /// def(l) of [T] Def. 6: the atoms constrained on every transition
  /// entering \p location, plus all constants. For the entry location
  /// (which has no incoming transitions in a well-defined DCP) these are
  /// the constants only.
  std::set<dcp_atomt> defined_at(dcp_locationt location) const;

  /// use(l) of [T] Def. 6: the atoms occurring on a right-hand side (or as
  /// symbolic increment) of a transition leaving \p location.
  std::set<dcp_atomt> used_at(dcp_locationt location) const;

  /// Checks the preconditions of the bound algorithms: entry and exit are
  /// set, the entry has no incoming transitions, the DCP is fan-in free
  /// ([T] Def. 4) and well-defined ([T] Def. 6).
  /// \return a description of each violation; empty if all checks pass
  std::vector<std::string> check_well_formed() const;

  /// Prints a constraint as in "x' <= y - 1".
  std::string to_string(const difference_constraintt &constraint) const;

  /// Prints the DCP in the textual format read by parse_dcp.
  void output(std::ostream &out) const;

private:
  dcp_atomt add_atom(dcp_atom_infot info);

  std::vector<irep_idt> location_names;
  std::map<irep_idt, dcp_locationt> location_index;
  std::vector<dcp_atom_infot> atoms;
  std::map<irep_idt, dcp_atomt> atom_index;
  std::vector<dcp_transition_infot> transition_infos;
  std::map<irep_idt, dcp_transitiont> transition_index;
  std::vector<std::vector<dcp_transitiont>> outgoing_transitions;
  std::vector<std::vector<dcp_transitiont>> incoming_transitions;
  std::optional<dcp_locationt> entry_location;
  std::optional<dcp_locationt> exit_location;
};

/// A reset `(τ, a, c)` of a variable v: `v' <= a + c` on τ with a != v
/// ([T] Def. 19), or an increment/decrement `(τ, c)`: `v' <= v + c` with
/// c != 0 ([T] Defs. 19 and 34). The offset is `offset` plus the symbolic
/// constant `symbolic_offset`, if any.
struct dcp_updatet
{
  dcp_transitiont transition;
  dcp_atomt atom;
  mp_integer offset;
  std::optional<dcp_atomt> symbolic_offset;
};

/// The resets, increments and decrements of every variable of a DCP. The
/// DCP must outlive this object.
class dcp_updatest
{
public:
  explicit dcp_updatest(const dcpt &dcp);

  /// R(v) of [T] Def. 19 (with symbolic offsets per [T] Def. 48)
  const std::vector<dcp_updatet> &resets(dcp_atomt v) const
  {
    return reset_map.at(v);
  }

  /// I(v) of [T] Def. 19: `v' <= v + c` with c > 0, or with symbolic
  /// increment ([T] Def. 48)
  const std::vector<dcp_updatet> &increments(dcp_atomt v) const
  {
    return increment_map.at(v);
  }

  /// D(v) of [T] Def. 34: `v' <= v + c` with c < 0. The transitions are
  /// ξ(v) of [T] Sect. 3.6.
  const std::vector<dcp_updatet> &decrements(dcp_atomt v) const
  {
    return decrement_map.at(v);
  }

  /// The offset of an update as a bound expression.
  bound_exprt offset_expr(const dcp_updatet &update) const;

private:
  const dcpt &dcp;
  std::vector<std::vector<dcp_updatet>> reset_map;
  std::vector<std::vector<dcp_updatet>> increment_map;
  std::vector<std::vector<dcp_updatet>> decrement_map;
};

#endif // CPROVER_BOUND_ANALYSIS_DCP_H
