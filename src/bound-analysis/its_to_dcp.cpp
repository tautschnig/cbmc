/*******************************************************************\

Module: Abstraction of integer transition systems into DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Abstraction of integer transition systems into DCPs

#include "its_to_dcp.h"

#include <util/graph.h>
#include <util/message.h>

#include <algorithm>

const its_normt *its_to_dcp_resultt::find_norm(const irep_idt &name) const
{
  const auto atom = dcp.find_atom(name);
  if(!atom.has_value())
    return nullptr;
  const auto it = norm_of_atom.find(*atom);
  return it == norm_of_atom.end() ? nullptr : &norms[it->second];
}

namespace
{
/// \return \p name, or \p name followed by primes, whichever is not yet the
///   name of an atom of \p dcp
std::string unique_atom_name(const dcpt &dcp, std::string name)
{
  while(dcp.find_atom(name).has_value())
    name += "'";
  return name;
}

/// An ITS transition after normalisation (step 1 of the file documentation
/// of its_to_dcp.h).
struct normal_transitiont
{
  its_locationt source = 0;
  its_locationt target = 0;
  its_conjunctiont guard;
  /// The guard and the side conditions of the transition: the bounds hold
  /// on runs on which the side conditions hold, so solver queries may
  /// assume them (norms come from the guard only)
  its_conjunctiont assumed;
  /// Updates of the program variables; entry values are never updated
  std::map<its_vart, its_polynomialt> update;
  /// Whether source and target are in the same SCC
  bool cyclic = false;
};

/// The right-hand side of a constraint of Abstraction I: a norm with an
/// integer or symbolic offset, or a natural-number literal.
struct abstract_constraintt
{
  /// The norm on the right-hand side; empty for a literal
  std::optional<std::size_t> rhs;
  /// The integer offset, or the value of the literal
  mp_integer offset;
  /// The norm (a symbolic constant) of a symbolic offset
  std::optional<std::size_t> symbolic_offset;
  /// Whether the constraint was checked semantically and already holds for
  /// the clamped norms with this offset
  bool clamped = false;
};

class its_to_dcp_convertert
{
public:
  its_to_dcp_convertert(
    const itst &its,
    const its_to_dcp_optionst &options,
    const std::vector<its_locationt> &location_classes,
    message_handlert &message_handler)
    : its(its),
      options(options),
      location_classes(location_classes),
      log(message_handler),
      solver(its, message_handler)
  {
    solver.deadline = options.deadline;
  }

  its_to_dcp_resultt operator()();

private:
  const itst &its;
  const its_to_dcp_optionst &options;
  const std::vector<its_locationt> &location_classes;
  messaget log;
  its_solvert solver;

  its_locationt location_class(its_locationt l) const
  {
    return location_classes.empty() ? l : location_classes.at(l);
  }

  std::vector<normal_transitiont> transitions;
  /// per location: the program variables live there
  std::vector<std::set<its_vart>> live;
  /// per SCC: the variables modified on its transitions
  std::map<std::size_t, std::set<its_vart>> modified_in_scc;
  std::vector<std::size_t> scc_of;

  std::vector<its_normt> norms;
  std::map<its_polynomialt, std::size_t> norm_index;
  /// norms by the part of their polynomial that mentions program variables
  std::map<its_polynomialt, std::vector<std::size_t>> norms_by_key;
  std::size_t norms_not_created = 0;
  std::size_t variable_norms = 0;
  std::size_t semantic_count = 0;

  /// per transition: the constraint for each norm (by index of its lhs)
  std::vector<std::map<std::size_t, abstract_constraintt>> constraints;
  /// per location: variable norms e with e >= 1 whenever the location is
  /// reached
  std::vector<std::set<std::size_t>> facts;

  bool is_entry_value(its_vart v) const
  {
    return its.variable(v).kind == its_variable_infot::kindt::ENTRY_VALUE;
  }

  bool is_temporary(its_vart v) const
  {
    return its.variable(v).is_temporary();
  }

  void normalise();
  /// Replaces the auxiliary temporaries (of divisions, remainders, shifts)
  /// that the guard and side conditions of \p n fix to a constant, such as
  /// the quotient of `128 / 2`, by that constant.
  void fix_temporaries(normal_transitiont &n);
  /// Computes `reachable`.
  void compute_reachability();
  /// per location: whether it is reachable from the entry; transitions
  /// from other locations are never taken, so any constraint holds on them
  std::vector<bool> reachable;
  void compute_sccs();
  void compute_liveness();
  void initial_norms();
  void add_guard_norms(const normal_transitiont &t, bool equalities);
  /// Whether \p e may decrease on a transition of SCC \p scc, directly or
  /// after flowing into another expression: false if on every transition
  /// of the SCC its post-value is e plus a non-negative integer, or a
  /// constant. Norms that cannot decrease (even after the renaming of
  /// [T] Sect. 3.5.3 merges them with others) are no local bounds ([T]
  /// Sect. 3.6), so guard constraints yield no such initial norms.
  bool may_decrease(const its_polynomialt &e, std::size_t scc) const;
  /// Location invariants for Abstraction II (guard propagation, [T] p. 32)
  void compute_facts();
  /// The guard of transition \p t together with the facts of its source
  its_conjunctiont premise(std::size_t t) const;
  void abstract_transitions();
  void abstract(std::size_t e1, std::size_t t);
  void abstract_semantically(
    std::size_t e1,
    std::size_t t,
    const its_polynomialt &post);
  /// \return the constraint resetting a norm to the constant \p value
  abstract_constraintt reset_to_constant(const its_polynomialt &value);
  /// Replaces a reset `[e1]' <= k` to a literal on a transition τ inside an
  /// SCC by `[e1]' <= [e2] - 1` if e1 is constrained by `[e1]' <= [e2] + c`
  /// on another transition with the same source, and e2 >= k + 1 holds on
  /// τ. Example: `len = min(bytes, 256); ...; bytes -= len;`
  /// resets bytes - len to 0 on the path with bytes < 256 and decrements it
  /// on the other path; as a decrement on both paths, bytes is a local
  /// bound. The reset value is lost, but the parallel transition bounds e1
  /// by e2 anyway. With e2 = e1, this is the flag abstraction of [T]
  /// Sect. 4.1.2 (`b := false` becomes `b' <= b - 1` if b holds before).
  void prefer_decrements();
  std::size_t decrement_count = 0;
  void cleanup(its_to_dcp_statisticst &statistics);
  its_to_dcp_resultt build_dcp();

  /// The part of \p p whose monomials mention a variable that is not an
  /// entry value.
  its_polynomialt key_of(const its_polynomialt &p) const;

  /// \return the index of the norm \p p, creating it if needed; or an
  ///   empty optional if the limits forbid creating it
  std::optional<std::size_t> add_norm(
    const its_polynomialt &p,
    its_normt::origint origin,
    std::size_t depth);

  std::string display(const its_polynomialt &p) const;
  std::string name_of(its_vart v) const;
};

std::string its_to_dcp_convertert::name_of(its_vart v) const
{
  const its_variable_infot &info = its.variable(v);
  if(info.kind == its_variable_infot::kindt::ENTRY_VALUE)
    return its.variable_name(*info.entry_value_of);
  return its.variable_name(v);
}

std::string its_to_dcp_convertert::display(const its_polynomialt &p) const
{
  const std::string text =
    p.to_string([this](its_vart v) { return name_of(v); });
  const its_intervalt range =
    its_conjunctiont{}.bounds(p, [this](its_vart v) { return its.range(v); });
  if(range.lower.has_value() && *range.lower >= 0)
    return p.terms().size() > 1 ? "(" + text + ")" : text;
  return "max(" + text + ", 0)";
}

its_polynomialt its_to_dcp_convertert::key_of(const its_polynomialt &p) const
{
  its_polynomialt key;
  for(const auto &term : p.terms())
  {
    const bool mentions_variable = std::any_of(
      term.first.begin(),
      term.first.end(),
      [this](const std::pair<const its_vart, std::size_t> &factor)
      { return !is_entry_value(factor.first); });
    if(!mentions_variable)
      continue;
    its_polynomialt monomial = its_polynomialt::constant(term.second);
    for(const auto &factor : term.first)
    {
      for(std::size_t i = 0; i < factor.second; ++i)
        monomial *= its_polynomialt::variable(factor.first);
    }
    key += monomial;
  }
  return key;
}

std::optional<std::size_t> its_to_dcp_convertert::add_norm(
  const its_polynomialt &p,
  its_normt::origint origin,
  std::size_t depth)
{
  const auto it = norm_index.find(p);
  if(it != norm_index.end())
    return it->second;

  // variable norms are limited; constants (reset values and symbolic
  // increments) are always created
  const its_polynomialt key = key_of(p);
  if(
    !key.is_zero() &&
    (variable_norms >= options.max_norms || depth > options.max_depth))
  {
    ++norms_not_created;
    return {};
  }
  if(!key.is_zero())
    ++variable_norms;

  its_normt norm;
  norm.polynomial = p;
  norm.is_constant = key.is_zero();
  norm.origin = norm.is_constant ? its_normt::origint::CONSTANT : origin;
  norm.depth = depth;
  norm.display = display(p);
  const std::size_t index = norms.size();
  norms.push_back(std::move(norm));
  norm_index.emplace(p, index);
  if(!key.is_zero())
    norms_by_key[key].push_back(index);
  return index;
}

void its_to_dcp_convertert::normalise()
{
  const its_locationt entry = its.entry();

  // inputs with an entry-value ghost, and those that are never updated
  std::map<its_vart, its_vart> ghost_of;
  for(its_vart v = 0; v < its.variables().size(); ++v)
  {
    const its_variable_infot &info = its.variable(v);
    if(info.kind == its_variable_infot::kindt::ENTRY_VALUE)
      ghost_of.emplace(*info.entry_value_of, v);
  }
  std::set<its_vart> updated;
  for(const auto &t : its.transitions())
  {
    for(const auto &u : t.update)
    {
      if(u.second != its_polynomialt::variable(u.first))
        updated.insert(u.first);
    }
  }
  std::map<its_vart, its_polynomialt> at_entry;
  std::map<its_vart, its_polynomialt> frozen;
  for(const auto &g : ghost_of)
  {
    at_entry.emplace(g.first, its_polynomialt::variable(g.second));
    if(updated.count(g.first) == 0)
      frozen.emplace(g.first, its_polynomialt::variable(g.second));
  }

  for(const auto &t : its.transitions())
  {
    const auto &substitution = t.source == entry ? at_entry : frozen;
    normal_transitiont n;
    n.source = t.source;
    n.target = t.target;
    n.guard = t.guard.substitute(substitution);
    n.assumed = n.guard;
    for(const auto &side : t.side_conditions)
      n.assumed.add(side.constraint.substitute(substitution));
    for(const auto &u : t.update)
    {
      if(is_entry_value(u.first) || frozen.count(u.first) != 0)
        continue;
      its_polynomialt value = u.second.substitute(substitution);
      if(value != its_polynomialt::variable(u.first))
        n.update.emplace(u.first, std::move(value));
    }
    // an input that the entry transition does not update keeps its entry
    // value
    if(t.source == entry)
    {
      for(const auto &g : at_entry)
      {
        if(frozen.count(g.first) == 0)
          n.update.emplace(g.first, g.second);
      }
    }
    fix_temporaries(n);
    transitions.push_back(std::move(n));
  }
}

void its_to_dcp_convertert::fix_temporaries(normal_transitiont &n)
{
  // candidates: auxiliary temporaries in an equation of the guard over
  // auxiliary temporaries only, as for the division of a constant
  // (2 q + r = 128)
  std::set<its_vart> vars;
  for(const auto &c : n.guard.constraints())
  {
    if(c.kind() != its_constraintt::kindt::EQ)
      continue;
    const std::set<its_vart> in_c = c.lhs().variables();
    const bool only_auxiliaries = std::all_of(
      in_c.begin(),
      in_c.end(),
      [this](its_vart v)
      {
        const auto &info = its.variable(v);
        return info.is_temporary() && info.reason.has_value() &&
               info.reason->kind == its_reasont::kindt::AUXILIARY;
      });
    if(only_auxiliaries)
      vars.insert(in_c.begin(), in_c.end());
  }

  std::map<its_vart, its_polynomialt> substitution;
  std::size_t tried = 0;
  for(const its_vart v : vars)
  {
    const auto &info = its.variable(v);
    if(
      !info.is_temporary() || !info.reason.has_value() ||
      info.reason->kind != its_reasont::kindt::AUXILIARY ||
      tried++ >= options.max_fixed_temporaries)
    {
      continue;
    }
    const auto value = solver.fixed_value(n.assumed, v);
    if(value.has_value())
      substitution.emplace(v, its_polynomialt::constant(*value));
  }
  if(substitution.empty())
    return;
  n.guard = n.guard.substitute(substitution);
  n.assumed = n.assumed.substitute(substitution);
  for(auto &u : n.update)
    u.second = u.second.substitute(substitution);
}

void its_to_dcp_convertert::compute_reachability()
{
  reachable.assign(its.locations().size(), false);
  reachable[its.entry()] = true;
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &t : transitions)
    {
      if(reachable[t.source] && !reachable[t.target])
      {
        reachable[t.target] = true;
        changed = true;
      }
    }
  }
}

void its_to_dcp_convertert::compute_sccs()
{
  grapht<graph_nodet<empty_edget>> graph;
  graph.resize(its.locations().size());
  for(const auto &t : transitions)
    graph.add_edge(t.source, t.target);
  graph.SCCs(scc_of);

  for(auto &t : transitions)
  {
    t.cyclic = scc_of[t.source] == scc_of[t.target];
    if(!t.cyclic)
      continue;
    auto &modified = modified_in_scc[scc_of[t.source]];
    for(const auto &u : t.update)
      modified.insert(u.first);
  }
}

void its_to_dcp_convertert::compute_liveness()
{
  live.assign(its.locations().size(), {});
  const auto add_program_variables =
    [this](const std::set<its_vart> &vars, std::set<its_vart> &dest)
  {
    bool changed = false;
    for(const its_vart v : vars)
    {
      if(
        its.variable(v).kind == its_variable_infot::kindt::PROGRAM &&
        dest.insert(v).second)
      {
        changed = true;
      }
    }
    return changed;
  };

  bool changed = true;
  while(changed)
  {
    changed = false;
    for(const auto &t : transitions)
    {
      std::set<its_vart> used;
      t.guard.collect_variables(used);
      for(const its_vart v : live[t.target])
      {
        const auto u = t.update.find(v);
        if(u == t.update.end())
          used.insert(v);
        else
          u->second.collect_variables(used);
      }
      changed |= add_program_variables(used, live[t.source]);
    }
  }
}

void its_to_dcp_convertert::initial_norms()
{
  // inequalities first, so that the greedy choice of local bounds prefers
  // their norms; equalities (often an exit condition such as `j = 0` of an
  // inner loop) second
  for(const bool equalities : {false, true})
  {
    for(const auto &t : transitions)
    {
      if(t.cyclic)
        add_guard_norms(t, equalities);
    }
  }
}

void its_to_dcp_convertert::add_guard_norms(
  const normal_transitiont &t,
  bool equalities)
{
  const std::set<its_vart> &modified = modified_in_scc[scc_of[t.source]];
  for(const its_constraintt &c : t.guard.constraints())
  {
    if(
      c.is_true() || c.is_false() ||
      (c.kind() == its_constraintt::kindt::EQ) != equalities)
    {
      continue;
    }
    const std::set<its_vart> vars = c.lhs().variables();
    const bool has_temporary = std::any_of(
      vars.begin(), vars.end(), [this](its_vart v) { return is_temporary(v); });
    const bool has_modified = std::any_of(
      vars.begin(),
      vars.end(),
      [&modified](its_vart v) { return modified.count(v) != 0; });
    const bool has_variable = std::any_of(
      vars.begin(),
      vars.end(),
      [this](its_vart v) { return !is_entry_value(v); });
    if(has_temporary || !has_variable)
      continue;
    if(!has_modified && !options.all_guard_norms)
      continue;

    // a constraint that only restates the range of a variable's type
    const auto single = c.lhs().as_scaled_variable();
    if(single.has_value() && c.lhs() == its_polynomialt::variable(*single))
    {
      const its_intervalt range = its.range(*single);
      if(
        (c.kind() == its_constraintt::kindt::GE && range.lower &&
         *range.lower >= c.bound()) ||
        (c.kind() == its_constraintt::kindt::LE && range.upper &&
         *range.upper <= c.bound()))
      {
        continue;
      }
    }

    const its_polynomialt one = its_polynomialt::constant(1);
    const its_polynomialt bound = its_polynomialt::constant(c.bound());
    std::vector<its_polynomialt> candidates;
    if(
      c.kind() == its_constraintt::kindt::GE ||
      c.kind() == its_constraintt::kindt::EQ)
    {
      candidates.push_back(c.lhs() - bound + one);
    }
    if(
      c.kind() == its_constraintt::kindt::LE ||
      c.kind() == its_constraintt::kindt::EQ)
    {
      candidates.push_back(bound - c.lhs() + one);
    }
    for(const auto &e : candidates)
    {
      if(norm_index.count(e) == 0 && may_decrease(e, scc_of[t.source]))
        add_norm(e, its_normt::origint::GUARD, 0);
    }
  }
}

bool its_to_dcp_convertert::may_decrease(
  const its_polynomialt &e,
  std::size_t scc) const
{
  const its_polynomialt key = key_of(e);
  for(const auto &t : transitions)
  {
    if(!t.cyclic || scc_of[t.source] != scc)
      continue;
    const its_polynomialt post = e.substitute(t.update);
    const std::set<its_vart> vars = post.variables();
    if(std::any_of(
         vars.begin(),
         vars.end(),
         [this](its_vart v) { return is_temporary(v); }))
    {
      return true;
    }
    if(key_of(post) != key)
    {
      // e flows into another expression (which may decrease), unless it is
      // reset to a constant
      if(!key_of(post).is_zero())
        return true;
      continue;
    }
    const auto difference = (post - e).constant_value();
    if(!difference.has_value() || *difference < 0)
      return true;
  }
  return false;
}

abstract_constraintt
its_to_dcp_convertert::reset_to_constant(const its_polynomialt &value)
{
  abstract_constraintt result;
  const mp_integer integer_part = value.constant_term();
  const its_polynomialt symbolic_part = value.non_constant_part();
  if(symbolic_part.is_zero())
  {
    result.offset = std::max(integer_part, mp_integer{0});
    return result;
  }
  // [e]' <= [d - k] + k for k >= 0, or [e]' <= [d] exactly
  const bool split = integer_part >= 0;
  result.rhs =
    add_norm(split ? symbolic_part : value, its_normt::origint::CONSTANT, 0);
  // constants are always created
  CHECK_RETURN(result.rhs.has_value());
  result.offset = split ? integer_part : mp_integer{0};
  return result;
}

void its_to_dcp_convertert::abstract_semantically(
  std::size_t e1,
  std::size_t t,
  const its_polynomialt &post)
{
  if(!options.semantic_constraints)
    return;
  const normal_transitiont &transition = transitions[t];
  const its_polynomialt e = norms[e1].polynomial;
  const its_polynomialt zero;
  const its_polynomialt one = its_polynomialt::constant(1);

  // a temporary that is not an auxiliary of an exact encoding and that the
  // premise does not mention can take any value of its type, so the checks
  // below can only succeed by its range, which the syntactic check of
  // its_solvert covers; skipping the SAT calls saves time on real code,
  // where values read from memory are such temporaries
  std::set<its_vart> constrained;
  transition.assumed.collect_variables(constrained);
  const std::set<its_vart> vars = post.variables();
  const bool worth_sat = std::all_of(
    vars.begin(),
    vars.end(),
    [&](its_vart v)
    {
      const auto &info = its.variable(v);
      return !info.is_temporary() || constrained.count(v) != 0 ||
             (info.reason.has_value() &&
              info.reason->kind == its_reasont::kindt::AUXILIARY);
    });
  if(!worth_sat)
  {
    // the syntactic check only: [e]' <= [e] if e' - e <= 0 by intervals
    const auto ranges = [this](its_vart v) { return its.range(v); };
    if(transition.assumed.implies(its_constraintt::le(post - e, zero), ranges))
    {
      abstract_constraintt c;
      c.rhs = e1;
      c.offset = 0;
      c.clamped = true;
      constraints[t].emplace(e1, c);
      ++semantic_count;
    }
    return;
  }

  // [e]' <= [e] - 1: e >= 1 and e' <= e - 1 whenever the transition is taken
  if(
    transition.cyclic &&
    solver.check(transition.assumed, {its_constraintt::ge(post - e, zero)}) ==
      its_solvert::resultt::UNSATISFIABLE &&
    solver.implies(transition.assumed, its_constraintt::ge(e, one)))
  {
    abstract_constraintt c;
    c.rhs = e1;
    c.offset = -1;
    c.clamped = true;
    constraints[t].emplace(e1, c);
    ++semantic_count;
    return;
  }

  // [e]' <= [e]: e' <= 0 or e' <= e
  if(
    solver.check(
      transition.assumed,
      {its_constraintt::ge(post, one), its_constraintt::ge(post - e, one)}) ==
    its_solvert::resultt::UNSATISFIABLE)
  {
    abstract_constraintt c;
    c.rhs = e1;
    c.offset = 0;
    c.clamped = true;
    constraints[t].emplace(e1, c);
    ++semantic_count;
  }
}

void its_to_dcp_convertert::abstract(std::size_t e1, std::size_t t)
{
  if(constraints[t].count(e1) != 0)
    return;
  const normal_transitiont &transition = transitions[t];
  if(!reachable[transition.source])
  {
    // never taken: [e1]' <= 0 holds vacuously, and keeps e1 defined at the
    // target
    constraints[t].emplace(e1, abstract_constraintt{});
    return;
  }
  const its_normt norm = norms[e1];
  const its_polynomialt post = norm.polynomial.substitute(transition.update);

  const std::set<its_vart> vars = post.variables();
  if(std::any_of(
       vars.begin(),
       vars.end(),
       [this](its_vart v) { return is_temporary(v); }))
  {
    abstract_semantically(e1, t, post);
    return;
  }

  const its_polynomialt key = key_of(post);
  if(key.is_zero())
  {
    constraints[t].emplace(e1, reset_to_constant(post));
    return;
  }

  // a reset (not an increment or decrement of e1) to a value that the
  // guard bounds by a constant, as in `len = bytes < 256 ? bytes : 256`:
  // the constant is the more useful bound
  if(key != key_of(norm.polynomial))
  {
    const its_intervalt range =
      transition.guard.bounds(post, [](its_vart) { return its_intervalt{}; });
    if(range.upper.has_value())
    {
      abstract_constraintt c;
      c.offset = std::max(*range.upper, mp_integer{0});
      constraints[t].emplace(e1, c);
      return;
    }
  }

  // a norm e2 with e1' - e2 an integer, e1 itself preferred, then the norm
  // that equals e1' without its integer part (the match of [T] p. 31);
  // else one with e1' - e2 a symbolic constant
  std::vector<std::size_t> candidates;
  const auto by_key = norms_by_key.find(key);
  if(by_key != norms_by_key.end())
    candidates = by_key->second;
  const its_polynomialt stripped = post.non_constant_part();
  std::stable_partition(
    candidates.begin(),
    candidates.end(),
    [this, &stripped](std::size_t c)
    { return norms[c].polynomial == stripped; });
  std::stable_partition(
    candidates.begin(),
    candidates.end(),
    [e1](std::size_t c) { return c == e1; });

  for(const std::size_t e2 : candidates)
  {
    const its_polynomialt difference = post - norms[e2].polynomial;
    const auto value = difference.constant_value();
    if(!value.has_value())
      continue;
    abstract_constraintt c;
    c.rhs = e2;
    c.offset = *value;
    constraints[t].emplace(e1, c);
    if(
      e2 == e1 && *value <= -2 && transition.cyclic && options.shifted_norms &&
      norm.origin != its_normt::origint::SHIFTED)
    {
      add_norm(
        norm.polynomial + its_polynomialt::constant(-*value - 1),
        its_normt::origint::SHIFTED,
        norm.depth);
    }
    return;
  }

  for(const std::size_t e2 : candidates)
  {
    const its_polynomialt difference = post - norms[e2].polynomial;
    abstract_constraintt c;
    c.rhs = e2;
    c.offset = 0;
    c.symbolic_offset = add_norm(difference, its_normt::origint::CONSTANT, 0);
    CHECK_RETURN(c.symbolic_offset.has_value());
    constraints[t].emplace(e1, c);
    return;
  }

  // step 2.b of [T] p. 31: a new norm
  const mp_integer integer_part = post.constant_term();
  const auto e3 = add_norm(
    post.non_constant_part(), its_normt::origint::DERIVED, norm.depth + 1);
  if(!e3.has_value())
    return;
  abstract_constraintt c;
  c.rhs = *e3;
  c.offset = integer_part;
  constraints[t].emplace(e1, c);
}

void its_to_dcp_convertert::abstract_transitions()
{
  constraints.assign(transitions.size(), {});
  for(std::size_t e1 = 0; e1 < norms.size(); ++e1)
  {
    if(norms[e1].is_constant)
      continue;
    const std::set<its_vart> vars = norms[e1].polynomial.variables();
    for(std::size_t t = 0; t < transitions.size(); ++t)
    {
      const std::set<its_vart> &live_at_target = live[transitions[t].target];
      const bool defined = std::all_of(
        vars.begin(),
        vars.end(),
        [&](its_vart v)
        { return is_entry_value(v) || live_at_target.count(v) != 0; });
      if(defined)
        abstract(e1, t);
    }
  }
}

its_conjunctiont its_to_dcp_convertert::premise(std::size_t t) const
{
  its_conjunctiont result = transitions[t].assumed;
  for(const std::size_t e : facts[transitions[t].source])
  {
    result.add(
      its_constraintt::ge(norms[e].polynomial, its_polynomialt::constant(1)));
  }
  return result;
}

void its_to_dcp_convertert::compute_facts()
{
  // [T] p. 32 propagates a guard y to the transitions leaving l3 if y is a
  // guard on all transitions entering l3 and does not decrease on them. We
  // compute the greatest fixpoint of: e is a fact at l if e >= 1 holds
  // after every transition entering l, given its guard and the facts at its
  // source. Only norms that Abstraction II asks about are considered.
  const std::size_t locations = its.locations().size();
  facts.assign(locations, {});
  std::set<std::size_t> needed;
  for(const auto &per_transition : constraints)
  {
    for(const auto &c : per_transition)
    {
      if(
        c.second.rhs.has_value() && !c.second.clamped && c.second.offset < 0 &&
        !norms[*c.second.rhs].is_constant)
      {
        needed.insert(*c.second.rhs);
      }
    }
  }
  if(needed.empty())
    return;

  std::vector<std::vector<std::size_t>> reachable_incoming(locations);
  for(std::size_t t = 0; t < transitions.size(); ++t)
  {
    // transitions that are never taken do not invalidate facts
    if(reachable[transitions[t].source])
      reachable_incoming[transitions[t].target].push_back(t);
  }
  for(its_locationt l = 0; l < locations; ++l)
  {
    if(l != its.entry() && !reachable_incoming[l].empty())
      facts[l] = needed;
  }

  // a fact that failed once fails forever, as facts only shrink
  std::set<std::pair<std::size_t, std::size_t>> failed;
  const its_polynomialt one = its_polynomialt::constant(1);
  bool changed = true;
  while(changed)
  {
    changed = false;
    for(its_locationt l = 0; l < locations; ++l)
    {
      for(auto it = facts[l].begin(); it != facts[l].end();)
      {
        const std::size_t e = *it;
        bool holds = true;
        for(const std::size_t t : reachable_incoming[l])
        {
          if(failed.count({t, e}) != 0)
          {
            holds = false;
            break;
          }
          const its_polynomialt post =
            norms[e].polynomial.substitute(transitions[t].update);
          if(!solver.implies(premise(t), its_constraintt::ge(post, one)))
          {
            failed.emplace(t, e);
            holds = false;
            break;
          }
        }
        if(holds)
          ++it;
        else
        {
          it = facts[l].erase(it);
          changed = true;
        }
      }
    }
  }
}

void its_to_dcp_convertert::prefer_decrements()
{
  const its_polynomialt one = its_polynomialt::constant(1);
  for(std::size_t t = 0; t < transitions.size(); ++t)
  {
    const normal_transitiont &transition = transitions[t];
    if(!transition.cyclic)
      continue;
    for(auto &entry : constraints[t])
    {
      abstract_constraintt &c = entry.second;
      if(c.rhs.has_value())
        continue;
      // a reset to the literal c.offset: candidates are the variable norms
      // that e1 depends on in transitions with the same source and target
      std::vector<std::size_t> candidates;
      for(std::size_t u = 0; u < transitions.size(); ++u)
      {
        if(
          u == t || transitions[u].source != transition.source ||
          location_class(transitions[u].target) !=
            location_class(transition.target))
        {
          continue;
        }
        const auto other = constraints[u].find(entry.first);
        if(
          other != constraints[u].end() && other->second.rhs.has_value() &&
          !norms[*other->second.rhs].is_constant &&
          std::find(candidates.begin(), candidates.end(), *other->second.rhs) ==
            candidates.end())
        {
          candidates.push_back(*other->second.rhs);
        }
      }
      for(const std::size_t e2 : candidates)
      {
        if(solver.implies(
             premise(t),
             its_constraintt::ge(
               norms[e2].polynomial, its_polynomialt::constant(c.offset + 1))))
        {
          c.rhs = e2;
          c.offset = -1;
          c.clamped = true;
          ++decrement_count;
          break;
        }
      }
    }
  }
}

void its_to_dcp_convertert::cleanup(its_to_dcp_statisticst &statistics)
{
  const std::size_t locations = its.locations().size();
  std::vector<std::vector<std::size_t>> incoming(locations);
  for(std::size_t t = 0; t < transitions.size(); ++t)
    incoming[transitions[t].target].push_back(t);

  const auto is_defined = [this](
                            const std::set<std::size_t> &defined,
                            const std::optional<std::size_t> &norm)
  {
    return !norm.has_value() || norms[*norm].is_constant ||
           defined.count(*norm) != 0;
  };

  bool changed = true;
  while(changed)
  {
    changed = false;
    for(its_locationt l = 0; l < locations; ++l)
    {
      // def(l) of [T] Def. 6; constants only if there is no incoming
      // transition (as for the entry location)
      std::set<std::size_t> defined;
      bool first = true;
      for(const std::size_t t : incoming[l])
      {
        std::set<std::size_t> constrained;
        for(const auto &c : constraints[t])
          constrained.insert(c.first);
        if(first)
          defined = std::move(constrained);
        else
        {
          std::set<std::size_t> intersection;
          std::set_intersection(
            defined.begin(),
            defined.end(),
            constrained.begin(),
            constrained.end(),
            std::inserter(intersection, intersection.begin()));
          defined = std::move(intersection);
        }
        first = false;
      }

      for(std::size_t t = 0; t < transitions.size(); ++t)
      {
        if(transitions[t].source != l)
          continue;
        for(auto it = constraints[t].begin(); it != constraints[t].end();)
        {
          if(
            is_defined(defined, it->second.rhs) &&
            is_defined(defined, it->second.symbolic_offset))
          {
            ++it;
            continue;
          }
          it = constraints[t].erase(it);
          ++statistics.removed_constraints;
          changed = true;
        }
      }
    }
  }
}

its_to_dcp_resultt its_to_dcp_convertert::build_dcp()
{
  its_to_dcp_resultt result;
  dcpt &dcp = result.dcp;
  for(const auto &location : its.locations())
    dcp.add_location(location.name);
  dcp.set_entry(its.entry());
  if(its.exit().has_value())
    dcp.set_exit(*its.exit());
  else
    dcp.set_exit(dcp.add_location("exit"));

  // atoms for the norms that occur in a constraint
  std::vector<bool> used(norms.size(), false);
  for(const auto &per_transition : constraints)
  {
    for(const auto &c : per_transition)
    {
      used[c.first] = true;
      if(c.second.rhs.has_value())
        used[*c.second.rhs] = true;
      if(c.second.symbolic_offset.has_value())
        used[*c.second.symbolic_offset] = true;
    }
  }
  for(std::size_t i = 0; i < norms.size(); ++i)
  {
    if(!used[i])
      continue;
    its_normt &norm = norms[i];
    if(norm.is_constant)
    {
      // bounds name their symbolic constants by the display
      norm.display = unique_atom_name(dcp, norm.display);
      norm.atom = dcp.add_symbolic_constant(norm.display);
    }
    else
    {
      // name_of prints an entry value like the variable it copies, so a norm
      // over x and one over x's entry value may print alike; then the entry
      // values keep their own names
      std::string name =
        "[" +
        norm.polynomial.to_string([this](its_vart v) { return name_of(v); }) +
        "]";
      if(dcp.find_atom(name).has_value())
      {
        name = "[" +
               norm.polynomial.to_string([this](its_vart v)
                                         { return its.variable_name(v); }) +
               "]";
      }
      norm.atom = dcp.add_variable(unique_atom_name(dcp, name));
    }
    result.norm_of_atom.emplace(norm.atom, i);
  }

  for(std::size_t t = 0; t < transitions.size(); ++t)
  {
    const normal_transitiont &transition = transitions[t];
    std::vector<difference_constraintt> dcs;
    for(const auto &entry : constraints[t])
    {
      const abstract_constraintt &c = entry.second;
      difference_constraintt dc;
      dc.lhs = norms[entry.first].atom;
      if(!c.rhs.has_value())
      {
        dc.rhs = dcp.literal(c.offset);
        dc.offset = 0;
      }
      else
      {
        dc.rhs = norms[*c.rhs].atom;
        dc.offset = c.offset;
        if(c.symbolic_offset.has_value())
          dc.symbolic_offset = norms[*c.symbolic_offset].atom;
        else if(c.offset < 0 && !c.clamped)
        {
          // Abstraction II ([T] Sect. 2.2.2), with the full decrement if
          // e2 >= -c holds whenever the transition is taken
          const its_polynomialt &e2 = norms[*c.rhs].polynomial;
          const its_conjunctiont known = premise(t);
          if(solver.implies(
               known,
               its_constraintt::ge(e2, its_polynomialt::constant(-c.offset))))
          {
            dc.offset = c.offset;
          }
          else if(
            c.offset < -1 &&
            solver.implies(
              known, its_constraintt::ge(e2, its_polynomialt::constant(1))))
          {
            dc.offset = -1;
          }
          else
            dc.offset = 0;
        }
      }
      dcs.push_back(dc);
    }
    result.statistics.constraints += dcs.size();
    dcp.add_transition(
      "t" + std::to_string(t),
      transition.source,
      transition.target,
      std::move(dcs));
  }

  return result;
}

its_to_dcp_resultt its_to_dcp_convertert::operator()()
{
  normalise();
  compute_reachability();
  compute_sccs();
  compute_liveness();
  initial_norms();
  abstract_transitions();
  its_to_dcp_statisticst statistics;
  cleanup(statistics);
  compute_facts();
  prefer_decrements();
  cleanup(statistics);
  its_to_dcp_resultt result = build_dcp();

  result.norms = norms;
  result.statistics.norms = norms.size();
  for(const auto &n : norms)
  {
    if(!n.is_constant)
      ++result.statistics.variable_norms;
  }
  result.statistics.semantic_constraints = semantic_count;
  result.statistics.removed_constraints = statistics.removed_constraints;
  result.statistics.norms_not_created = norms_not_created;
  result.statistics.solver = solver.statistics();

  const auto errors = result.dcp.check_well_formed();
  INVARIANT(
    errors.empty(),
    "the abstraction yields a well-formed DCP: " +
      (errors.empty() ? std::string{} : errors.front()));
  return result;
}
} // namespace

its_to_dcp_resultt its_to_dcp(
  const itst &its,
  const its_to_dcp_optionst &options,
  message_handlert &message_handler,
  const std::vector<its_locationt> &location_classes)
{
  return its_to_dcp_convertert{
    its, options, location_classes, message_handler}();
}
