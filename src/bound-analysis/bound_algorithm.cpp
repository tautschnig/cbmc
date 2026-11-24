/*******************************************************************\

Module: Transition and variable bounds of DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Transition and variable bounds of DCPs

#include "bound_algorithm.h"

#include <ostream>

/// Marks \p key as being computed for the lifetime of the object, for the
/// detection of cyclic computations.
template <typename T>
class active_guardt
{
public:
  active_guardt(std::set<T> &active, T key)
    : active(active), key(std::move(key))
  {
    active.insert(this->key);
  }

  ~active_guardt()
  {
    active.erase(key);
  }

  active_guardt(const active_guardt &) = delete;
  active_guardt &operator=(const active_guardt &) = delete;

private:
  std::set<T> &active;
  T key;
};

bound_algorithmt::bound_algorithmt(
  const dcpt &dcp,
  local_bound_mappingt local_bounds,
  const bound_algorithm_optionst &options)
  : dcp(dcp),
    zeta(std::move(local_bounds)),
    options(options),
    updates(dcp),
    reset_graph(dcp)
{
  PRECONDITION(zeta.size() == dcp.transitions().size());
}

bound_exprt bound_algorithmt::transition_bound(dcp_transitiont transition)
{
  PRECONDITION(transition < zeta.size());

  const auto cached = tb_cache.find(transition);
  if(cached != tb_cache.end())
    return cached->second;
  if(tb_active.count(transition) != 0)
    return bound_exprt::infinity();
  const active_guardt<dcp_transitiont> guard{tb_active, transition};

  // [T] Defs. 46 and 47: the sum over the local bound set. TB(τ) = ζ(τ) if
  // ζ(τ) is not a variable ([T] Def. 27; Def. 40 writes "ζ(τ) ∈ C", which
  // we read as "∉ V" so that 1 and inf are covered, loopus-spec Q6).
  bound_exprt result;
  if(zeta[transition].empty())
    result = bound_exprt::infinity();
  for(const local_boundt &b : zeta[transition])
  {
    if(!b.is_variable())
    {
      result += b.expression;
      continue;
    }
    bound_exprt term = bound_of_local_bound(*b.variable);
    if(options.integer_division && zeta[transition].size() == 1)
    {
      // [T] Sect. 4.2.3: τ decreases its local bound by at least k
      const difference_constraintt *c =
        dcp.transition(transition).find_constraint(*b.variable);
      if(
        c != nullptr && c->rhs == *b.variable &&
        !c->symbolic_offset.has_value() && c->offset <= -2 &&
        !term.is_infinity())
      {
        term = floor_div(term, -c->offset);
      }
    }
    result += term;
  }

  tb_cache.emplace(transition, result);
  return result;
}

bound_exprt bound_algorithmt::transition_bound(
  const std::vector<dcp_transitiont> &transitions)
{
  bound_exprt result;
  for(const dcp_transitiont t : transitions)
    result += transition_bound(t);
  return result;
}

bound_exprt
bound_algorithmt::joint_bound(const std::vector<dcp_transitiont> &transitions)
{
  std::vector<std::pair<dcp_transitiont, bound_exprt>> terms;
  for(const dcp_transitiont t : transitions)
    terms.emplace_back(t, bound_exprt::constant(1));
  return weighted_bound(terms);
}

bound_exprt bound_algorithmt::weighted_bound(
  const std::vector<std::pair<dcp_transitiont, bound_exprt>> &terms)
{
  bound_exprt result;
  if(!options.joint_bounds || options.path_sensitive)
  {
    for(const auto &term : terms)
      result += transition_bound(term.first) * term.second;
    return result;
  }

  if(!location_on_cycle.has_value())
  {
    const std::vector<bool> on_cycle = transitions_on_cycles(
      dcp, std::vector<bool>(dcp.transitions().size(), false), false);
    location_on_cycle = std::vector<bool>(dcp.number_of_locations(), false);
    for(dcp_transitiont t = 0; t < on_cycle.size(); ++t)
    {
      if(on_cycle[t])
        (*location_on_cycle)[dcp.transition(t).source] = true;
    }
  }

  // groups by source location (key first = true) or by local bound
  std::map<std::pair<bool, std::size_t>, std::vector<std::size_t>> groups;
  std::set<dcp_transitiont> seen;
  for(std::size_t i = 0; i < terms.size(); ++i)
  {
    const dcp_transitiont t = terms[i].first;
    const bool distinct = seen.insert(t).second;
    PRECONDITION_WITH_DIAGNOSTICS(
      distinct,
      "joint bounds need distinct transitions",
      dcp.transition(t).name);
    const dcp_locationt source = dcp.transition(t).source;
    if(!(*location_on_cycle)[source])
    {
      groups[{true, source}].push_back(i);
      continue;
    }
    if(zeta[t].size() == 1 && zeta[t].front().is_variable())
    {
      const dcp_atomt v = *zeta[t].front().variable;
      const difference_constraintt *c = dcp.transition(t).find_constraint(v);
      if(
        c != nullptr && c->rhs == v && !c->symbolic_offset.has_value() &&
        c->offset < 0)
      {
        groups[{false, v}].push_back(i);
        continue;
      }
    }
    result += transition_bound(t) * terms[i].second;
  }

  for(const auto &group : groups)
  {
    bound_exprt separate;
    std::vector<bound_exprt> weights;
    mp_integer smallest_decrement = 0;
    for(const std::size_t i : group.second)
    {
      separate += transition_bound(terms[i].first) * terms[i].second;
      weights.push_back(terms[i].second);
      if(!group.first.first)
      {
        const mp_integer decrement = -dcp.transition(terms[i].first)
                                        .find_constraint(group.first.second)
                                        ->offset;
        if(smallest_decrement == 0 || decrement < smallest_decrement)
          smallest_decrement = decrement;
      }
    }
    if(group.second.size() == 1)
    {
      result += separate;
      continue;
    }
    bound_exprt count = bound_exprt::constant(1);
    if(!group.first.first)
    {
      count = bound_of_local_bound(group.first.second);
      if(
        options.integer_division && smallest_decrement >= 2 &&
        !count.is_infinity())
      {
        count = floor_div(count, smallest_decrement);
      }
    }
    result += min(separate, count * max(std::move(weights)));
  }
  return result;
}

bound_exprt
bound_algorithmt::minimum_bound(const std::set<dcp_transitiont> &transitions)
{
  PRECONDITION(!transitions.empty());
  std::vector<bound_exprt> bounds;
  for(const dcp_transitiont t : transitions)
    bounds.push_back(transition_bound(t));
  return min(std::move(bounds));
}

bound_exprt bound_algorithmt::bound_of_local_bound(dcp_atomt v)
{
  const auto cached = term_cache.find(v);
  if(cached != term_cache.end())
    return cached->second;
  if(term_active.count(v) != 0)
    return bound_exprt::infinity();
  const active_guardt<dcp_atomt> guard{term_active, v};

  const bound_exprt result = options.reset_chains && reset_graph.is_dag()
                               ? reset_chain_term(v)
                               : context_free_reset_term(v);
  term_cache.emplace(v, result);
  return result;
}

bound_exprt bound_algorithmt::context_free_reset_term(dcp_atomt v)
{
  // [T] Def. 27:
  //   Incr(v) + Σ_{(t, a, c) ∈ R(v)} TB(t) × max(VB(a) + c, 0)
  // [T] Def. 40: VB(a, l1) for a reset on l1 -> l2.
  std::vector<std::pair<dcp_transitiont, bound_exprt>> terms;
  for(const dcp_updatet &reset : updates.resets(v))
  {
    const dcp_locationt source = dcp.transition(reset.transition).source;
    const bound_exprt value =
      variable_bound(reset.atom, source) + updates.offset_expr(reset);
    terms.emplace_back(reset.transition, max(value, bound_exprt::constant(0)));
  }
  return increments(v) + weighted_bound(terms);
}

bound_exprt bound_algorithmt::reset_chain_term(dcp_atomt v)
{
  // [T] Def. 31 (and Def. 42 with VB(in(κ), sl(κ))):
  //   Incr(∪_{κ ∈ R̄(v)} atm1(κ))
  //   + Σ_{κ ∈ R̄(v)} TB(trn(κ)) × max(VB(in(κ)) + c(κ), 0) + Incr(atm2(κ))
  bool complete = true;
  const std::vector<reset_chaint> chains = optimal_reset_chains(
    dcp, updates, reset_graph, v, options.max_reset_chains, &complete);
  if(!complete)
    return context_free_reset_term(v);

  // If v is never reset there is no chain, and the first term would lose
  // the increments of v; v is always in atm1 of its chains (one path from v
  // to v), so we add it to the union (our choice; for well-defined DCPs
  // every local bound variable is reset, [T] p. 42).
  std::set<dcp_atomt> single_path_atoms{v};
  bound_exprt chain_sum;
  // chains of length one are resets of v on distinct transitions, which
  // weighted_bound may bound jointly
  std::vector<std::pair<dcp_transitiont, bound_exprt>> direct_resets;
  for(const reset_chaint &chain : chains)
  {
    for(const dcp_atomt a : chain.atoms())
    {
      if(reset_graph.number_of_paths(a, v) <= 1)
        single_path_atoms.insert(a);
      else
        chain_sum += increments(a);
    }

    const bound_exprt value =
      variable_bound(chain.in(), chain.source_location(dcp)) +
      chain.offset(dcp);
    if(chain.edges.size() == 1)
    {
      direct_resets.emplace_back(
        chain.edges.front().transition, max(value, bound_exprt::constant(0)));
    }
    else
    {
      chain_sum += minimum_bound(chain.transitions()) *
                   max(value, bound_exprt::constant(0));
    }
  }
  chain_sum += weighted_bound(direct_resets);

  bound_exprt result;
  for(const dcp_atomt a : single_path_atoms)
    result += increments(a);
  return result + chain_sum;
}

bound_exprt bound_algorithmt::variable_bound(dcp_atomt atom)
{
  if(!dcp.is_variable(atom))
    return dcp.atom_expr(atom);
  if(!options.path_sensitive)
    return variable_bound_impl({atom, std::nullopt});

  // [T] Sect. 3.10.1: max over the locations where the variable is defined
  std::vector<bound_exprt> bounds;
  for(dcp_locationt l = 0; l < dcp.number_of_locations(); ++l)
  {
    if(dcp.defined_at(l).count(atom) != 0)
      bounds.push_back(variable_bound_impl({atom, l}));
  }
  if(bounds.empty())
    return bound_exprt::infinity();
  return max(std::move(bounds));
}

bound_exprt
bound_algorithmt::variable_bound(dcp_atomt atom, dcp_locationt location)
{
  if(!dcp.is_variable(atom))
    return dcp.atom_expr(atom);
  if(!options.path_sensitive)
    return variable_bound_impl({atom, std::nullopt});
  return variable_bound_impl({atom, location});
}

bound_exprt bound_algorithmt::variable_bound_impl(const vb_keyt &key)
{
  const auto cached = vb_cache.find(key);
  if(cached != vb_cache.end())
    return cached->second;
  if(vb_active.count(key) != 0)
    return bound_exprt::infinity();
  const active_guardt<vb_keyt> guard{vb_active, key};

  const dcp_atomt v = key.first;
  // [T] Def. 27: VB(v) = Incr(v) + max_{(_, a, c) ∈ R(v)} (VB(a) + c)
  // [T] Def. 40: VB(v, l) = Incr(v) + max_{(l1 -> l2, a, c) ∈ R(v)}
  //   (VB(a, l1) + c + max_{π ∈ S_a(l2, l)} SumID(π)(v)),
  //   where the inner max is 0 if S_a(l2, l) is empty.
  std::vector<bound_exprt> values;
  bool incomplete = false;
  for(const dcp_updatet &reset : updates.resets(v))
  {
    const auto &transition = dcp.transition(reset.transition);
    bound_exprt value = variable_bound(reset.atom, transition.source) +
                        updates.offset_expr(reset);
    if(key.second.has_value())
    {
      const dcp_path_sett &paths = acyclic(transition.target, *key.second);
      incomplete = incomplete || !paths.complete;
      if(!paths.paths.empty())
      {
        std::vector<bound_exprt> sums;
        for(const dcp_patht &path : paths.paths)
          sums.push_back(sum_of_increments(dcp, path, v));
        value += max(std::move(sums));
      }
    }
    values.push_back(std::move(value));
  }

  // A variable that is never reset has no bound; this does not happen in
  // well-defined DCPs at locations where the variable is defined.
  const bound_exprt result = values.empty() || incomplete
                               ? bound_exprt::infinity()
                               : increments(v) + max(std::move(values));
  vb_cache.emplace(key, result);
  return result;
}

bound_exprt bound_algorithmt::increments(dcp_atomt v)
{
  const auto cached = incr_cache.find(v);
  if(cached != incr_cache.end())
    return cached->second;
  if(incr_active.count(v) != 0)
    return bound_exprt::infinity();
  const active_guardt<dcp_atomt> guard{incr_active, v};

  bound_exprt result;
  if(!options.path_sensitive)
  {
    // [T] Def. 27: Incr(v) = Σ_{(τ, c) ∈ I(v)} TB(τ) × c
    std::vector<std::pair<dcp_transitiont, bound_exprt>> terms;
    for(const dcp_updatet &increment : updates.increments(v))
    {
      terms.emplace_back(increment.transition, updates.offset_expr(increment));
    }
    result = weighted_bound(terms);
  }
  else
  {
    // [T] Def. 40: Incr(v) = Σ_{π ∈ C+(v)} TB(trn(π)) × SumID(π)(v), with
    // one path per ≈-class (loopus-spec Q5: the examples of [T] list one
    // representative, e.g. C+([m]) = {τ1 ∘ τ2 ∘ τ3} on p. 68; counting
    // rotations separately would multiply increments by the cycle length).
    // With symbolic increments SumID may be positive without being a
    // positive constant; such paths are included with max(SumID, 0).
    const dcp_path_sett &paths = paths_for_increments();
    if(!paths.complete)
      result = bound_exprt::infinity();
    else
    {
      for(const dcp_patht &path : paths.paths)
      {
        const bound_exprt sum = sum_of_increments(dcp, path, v);
        const auto value = sum.constant_value();
        if(value.has_value() && *value <= 0)
          continue;
        const std::set<dcp_transitiont> transitions{path.begin(), path.end()};
        result +=
          minimum_bound(transitions) * max(sum, bound_exprt::constant(0));
      }
    }
  }

  incr_cache.emplace(v, result);
  return result;
}

const dcp_path_sett &bound_algorithmt::paths_for_increments()
{
  if(!cyclic_and_entry_exit_paths.has_value())
  {
    // C+(v) ranges over ∪_l S(l, l) ∪ S(lb, le) ([T] Def. 35)
    dcp_path_sett paths = simple_cycles(dcp, options.max_paths);
    if(dcp.entry() != dcp.exit())
    {
      const dcp_path_sett entry_exit =
        simple_paths(dcp, dcp.entry(), dcp.exit(), options.max_paths);
      paths.paths.insert(
        paths.paths.end(), entry_exit.paths.begin(), entry_exit.paths.end());
      paths.complete = paths.complete && entry_exit.complete;
    }
    cyclic_and_entry_exit_paths = std::move(paths);
  }
  return *cyclic_and_entry_exit_paths;
}

const dcp_path_sett &
bound_algorithmt::acyclic(dcp_locationt from, dcp_locationt to)
{
  const auto key = std::make_pair(from, to);
  auto it = acyclic_path_cache.find(key);
  if(it == acyclic_path_cache.end())
  {
    it = acyclic_path_cache
           .emplace(key, acyclic_paths(dcp, from, to, options.max_paths))
           .first;
  }
  return it->second;
}

void bound_algorithmt::output(std::ostream &out)
{
  for(dcp_transitiont t = 0; t < dcp.transitions().size(); ++t)
  {
    out << "TB(" << dcp.transition(t).name << ") = " << transition_bound(t)
        << "  [local bound " << local_bound_set_to_string(dcp, zeta[t])
        << "]\n";
  }
  for(const dcp_atomt v : dcp.variables())
    out << "VB(" << dcp.atom(v).name << ") = " << variable_bound(v) << '\n';
}
