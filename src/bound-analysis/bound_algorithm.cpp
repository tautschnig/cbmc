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
    if(b.is_variable())
      result += bound_of_local_bound(*b.variable);
    else
      result += b.expression;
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
  bound_exprt result = increments(v);
  for(const dcp_updatet &reset : updates.resets(v))
  {
    const dcp_locationt source = dcp.transition(reset.transition).source;
    const bound_exprt value =
      variable_bound(reset.atom, source) + updates.offset_expr(reset);
    result +=
      transition_bound(reset.transition) * max(value, bound_exprt::constant(0));
  }
  return result;
}

bound_exprt bound_algorithmt::reset_chain_term(dcp_atomt v)
{
  // [T] Def. 31 (and Def. 42 with VB(in(κ), sl(κ))):
  //   Incr(∪_{κ ∈ R̄(v)} atm1(κ))
  //   + Σ_{κ ∈ R̄(v)} TB(trn(κ)) × max(VB(in(κ)) + c(κ), 0) + Incr(atm2(κ))
  const std::vector<reset_chaint> chains =
    optimal_reset_chains(dcp, updates, reset_graph, v);

  // If v is never reset there is no chain, and the first term would lose
  // the increments of v; v is always in atm1 of its chains (one path from v
  // to v), so we add it to the union (our choice; for well-defined DCPs
  // every local bound variable is reset, [T] p. 42).
  std::set<dcp_atomt> single_path_atoms{v};
  bound_exprt chain_sum;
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
    chain_sum +=
      minimum_bound(chain.transitions()) * max(value, bound_exprt::constant(0));
  }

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
    for(const dcp_updatet &increment : updates.increments(v))
    {
      result +=
        transition_bound(increment.transition) * updates.offset_expr(increment);
    }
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
