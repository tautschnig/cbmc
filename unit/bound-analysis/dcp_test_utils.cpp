/*******************************************************************\

Module: Test utilities for the bound analysis

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Test utilities for the bound analysis

#include "dcp_test_utils.h"

#include <util/message.h>

#include <bound-analysis/dcp_parser.h>
#include <testing-utils/use_catch.h>

#include <algorithm>
#include <functional>
#include <set>
#include <sstream>

dcpt parse_test_dcp(const std::string &text)
{
  std::ostringstream errors;
  stream_message_handlert message_handler{errors};
  std::optional<dcpt> dcp = parse_dcp(text, message_handler);
  INFO(errors.str());
  REQUIRE(dcp.has_value());
  const std::vector<std::string> problems = dcp->check_well_formed();
  for(const auto &problem : problems)
    UNSCOPED_INFO(problem);
  REQUIRE(problems.empty());
  return std::move(*dcp);
}

dcp_transitiont transition(const dcpt &dcp, const std::string &name)
{
  const auto t = dcp.find_transition(name);
  INFO(name);
  REQUIRE(t.has_value());
  return *t;
}

dcp_atomt atom(const dcpt &dcp, const std::string &name)
{
  const auto a = dcp.find_atom(name);
  INFO(name);
  REQUIRE(a.has_value());
  return *a;
}

dcp_locationt location(const dcpt &dcp, const std::string &name)
{
  const auto l = dcp.find_location(name);
  INFO(name);
  REQUIRE(l.has_value());
  return *l;
}

namespace
{
struct statet
{
  dcp_locationt location;
  std::vector<mp_integer> values;

  bool operator<(const statet &other) const
  {
    if(location != other.location)
      return location < other.location;
    return values < other.values;
  }
};

/// Longest-path computation over the explicit state graph. The reward of
/// a run is the sum of the rewards of its transitions, or the maximum of
/// the rewards of its states.
class explorert
{
public:
  using edge_rewardt = std::function<mp_integer(dcp_transitiont)>;
  using state_rewardt = std::function<mp_integer(const statet &)>;

  explorert(
    const dcpt &dcp,
    const valuationt &valuation,
    edge_rewardt edge_reward,
    state_rewardt state_reward)
    : dcp(dcp),
      edge_reward(std::move(edge_reward)),
      state_reward(std::move(state_reward))
  {
    initial.location = dcp.entry();
    initial.values.resize(dcp.number_of_atoms(), 0);
    for(dcp_atomt a = 0; a < dcp.number_of_atoms(); ++a)
    {
      const dcp_atom_infot &info = dcp.atom(a);
      if(info.kind == dcp_atom_infot::kindt::LITERAL)
        initial.values[a] = info.value;
      else if(info.kind == dcp_atom_infot::kindt::SYMBOLIC_CONSTANT)
        initial.values[a] = valuation.at(info.name);
    }
  }

  explorationt run()
  {
    const resultt r = visit(initial);
    explorationt result;
    result.cyclic = cyclic;
    result.any_run = r.any_run;
    result.complete_run = r.complete_run;
    return result;
  }

private:
  struct resultt
  {
    mp_integer any_run;
    std::optional<mp_integer> complete_run;
  };

  const dcpt &dcp;
  edge_rewardt edge_reward;
  state_rewardt state_reward;
  statet initial;
  std::map<statet, resultt> memo;
  std::set<statet> active;
  bool cyclic = false;

  std::optional<statet> successor(const statet &state, dcp_transitiont t) const
  {
    statet next{dcp.transition(t).target, state.values};
    for(dcp_atomt a = 0; a < dcp.number_of_atoms(); ++a)
    {
      if(dcp.is_variable(a))
        next.values[a] = 0;
    }
    for(const auto &c : dcp.transition(t).constraints)
    {
      mp_integer value = state.values[c.rhs] + c.offset;
      if(c.symbolic_offset.has_value())
        value += state.values[*c.symbolic_offset];
      if(value < 0)
        return {};
      next.values[c.lhs] = value;
    }
    return next;
  }

  resultt visit(const statet &state)
  {
    const auto cached = memo.find(state);
    if(cached != memo.end())
      return cached->second;
    if(active.count(state) != 0)
    {
      cyclic = true;
      return {0, {}};
    }
    active.insert(state);

    const mp_integer here = state_reward(state);
    resultt result{here, {}};
    if(state.location == dcp.exit())
      result.complete_run = here;

    for(const dcp_transitiont t : dcp.outgoing(state.location))
    {
      const auto next = successor(state, t);
      if(!next.has_value())
        continue;
      const resultt r = visit(*next);
      const mp_integer w = edge_reward(t);
      result.any_run = std::max(result.any_run, w + r.any_run);
      if(r.complete_run.has_value())
      {
        const mp_integer c = std::max(here, w + *r.complete_run);
        if(!result.complete_run.has_value() || c > *result.complete_run)
          result.complete_run = c;
      }
    }

    active.erase(state);
    memo.emplace(state, result);
    return result;
  }
};
} // namespace

explorationt
max_executions(const dcpt &dcp, dcp_transitiont t, const valuationt &valuation)
{
  explorert explorer{
    dcp,
    valuation,
    [t](dcp_transitiont e) { return mp_integer{e == t ? 1 : 0}; },
    [](const statet &) { return mp_integer{0}; }};
  return explorer.run();
}

explorationt
max_value(const dcpt &dcp, dcp_atomt v, const valuationt &valuation)
{
  std::vector<bool> defined(dcp.number_of_locations(), false);
  for(dcp_locationt l = 0; l < dcp.number_of_locations(); ++l)
    defined[l] = dcp.defined_at(l).count(v) != 0;

  // The maximum over the states of a run is not additive; we encode it as a
  // longest path by using the state reward only and no edge reward, and
  // taking the maximum in visit (any_run = max(here, successors)).
  explorert explorer{
    dcp,
    valuation,
    [](dcp_transitiont) { return mp_integer{0}; },
    [v, defined](const statet &s)
    { return defined[s.location] ? s.values[v] : mp_integer{0}; }};
  return explorer.run();
}

std::vector<valuationt> all_valuations(const dcpt &dcp, unsigned max_value)
{
  std::vector<valuationt> result{valuationt{}};
  for(dcp_atomt a = 0; a < dcp.number_of_atoms(); ++a)
  {
    if(dcp.atom(a).kind != dcp_atom_infot::kindt::SYMBOLIC_CONSTANT)
      continue;
    std::vector<valuationt> extended;
    for(const auto &valuation : result)
    {
      for(unsigned value = 0; value <= max_value; ++value)
      {
        valuationt copy = valuation;
        copy[dcp.atom(a).name] = value;
        extended.push_back(std::move(copy));
      }
    }
    result = std::move(extended);
  }
  return result;
}

static std::string to_string(const valuationt &valuation)
{
  std::ostringstream out;
  for(const auto &entry : valuation)
    out << entry.first << "=" << entry.second << " ";
  return out.str();
}

/// Checks \p bound against the explored maximum for each valuation.
static void check_bound(
  const dcpt &dcp,
  const bound_exprt &bound,
  bool complete_runs_only,
  unsigned max_value,
  const std::function<explorationt(const valuationt &)> &explore)
{
  for(const valuationt &valuation : all_valuations(dcp, max_value))
  {
    const explorationt exploration = explore(valuation);
    INFO("valuation " << to_string(valuation) << " bound " << bound);
    REQUIRE_FALSE(exploration.cyclic);
    const std::optional<mp_integer> value = bound.evaluate(valuation);
    if(!value.has_value())
      continue;
    if(complete_runs_only)
    {
      if(exploration.complete_run.has_value())
        REQUIRE(*exploration.complete_run <= *value);
    }
    else
      REQUIRE(exploration.any_run <= *value);
  }
}

void check_transition_bound(
  const dcpt &dcp,
  dcp_transitiont t,
  const bound_exprt &bound,
  bool complete_runs_only,
  unsigned max_value)
{
  INFO("transition " << dcp.transition(t).name);
  check_bound(
    dcp,
    bound,
    complete_runs_only,
    max_value,
    [&](const valuationt &v) { return max_executions(dcp, t, v); });
}

void check_variable_bound(
  const dcpt &dcp,
  dcp_atomt v,
  const bound_exprt &bound,
  bool complete_runs_only,
  unsigned max_value)
{
  INFO("variable " << dcp.atom(v).name);
  check_bound(
    dcp,
    bound,
    complete_runs_only,
    max_value,
    [&](const valuationt &val) { return ::max_value(dcp, v, val); });
}
