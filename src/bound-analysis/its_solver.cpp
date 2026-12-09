/*******************************************************************\

Module: Satisfiability of ITS constraints

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Satisfiability of ITS constraints

#include "its_solver.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/exception_utils.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/std_expr.h>
#include <util/symbol_table.h>

#include <solvers/flattening/boolbv.h>
#include <solvers/sat/satcheck.h>

#include <algorithm>
#include <set>
#include <string>

its_solvert::its_solvert(const itst &its, message_handlert &message_handler)
  : its(its), message_handler(message_handler)
{
}

/// \return the number of bits of an unsigned representation of \p value,
///   which must be non-negative
static std::size_t bit_length(const mp_integer &value)
{
  PRECONDITION(value >= 0);
  std::size_t bits = 0;
  mp_integer power = 1;
  while(power <= value)
  {
    power *= 2;
    ++bits;
  }
  return bits;
}

std::optional<std::size_t>
its_solvert::width_of(const its_polynomialt &p, const mp_integer &bound) const
{
  mp_integer magnitude = bound >= 0 ? bound : -bound;
  mp_integer sum = 0;
  for(const auto &term : p.terms())
  {
    mp_integer product = term.second >= 0 ? term.second : -term.second;
    for(const auto &factor : term.first)
    {
      const its_intervalt range = its.range(factor.first);
      if(!range.lower.has_value() || !range.upper.has_value())
        return {};
      mp_integer m = 1;
      m = std::max(m, *range.lower >= 0 ? *range.lower : -*range.lower);
      m = std::max(m, *range.upper >= 0 ? *range.upper : -*range.upper);
      for(std::size_t i = 0; i < factor.second; ++i)
        product *= m;
    }
    sum += product;
  }
  magnitude = std::max(magnitude, sum);
  // one bit for the sign, one to spare for the comparison with the bound
  return bit_length(magnitude) + 2;
}

/// \return \p p as an expression of type \p type over the symbols
///   `its_solver::v<i>`
static exprt to_expr(
  const its_polynomialt &p,
  const signedbv_typet &type,
  std::set<its_vart> &vars)
{
  std::optional<exprt> sum;
  for(const auto &term : p.terms())
  {
    exprt product = from_integer(term.second, type);
    for(const auto &factor : term.first)
    {
      vars.insert(factor.first);
      const symbol_exprt v{
        "its_solver::v" + std::to_string(factor.first), type};
      for(std::size_t i = 0; i < factor.second; ++i)
        product = mult_exprt{product, v};
    }
    sum = sum.has_value() ? exprt{plus_exprt{*sum, product}} : product;
  }
  return sum.has_value() ? *sum : from_integer(0, type);
}

/// \return \p constraint as a Boolean expression over bit-vectors of type
///   \p type
static exprt to_expr(
  const its_constraintt &constraint,
  const signedbv_typet &type,
  std::set<its_vart> &vars)
{
  switch(constraint.kind())
  {
  case its_constraintt::kindt::TRUE:
    return true_exprt{};
  case its_constraintt::kindt::FALSE:
    return false_exprt{};
  case its_constraintt::kindt::GE:
    return binary_relation_exprt{
      to_expr(constraint.lhs(), type, vars),
      ID_ge,
      from_integer(constraint.bound(), type)};
  case its_constraintt::kindt::LE:
    return binary_relation_exprt{
      to_expr(constraint.lhs(), type, vars),
      ID_le,
      from_integer(constraint.bound(), type)};
  case its_constraintt::kindt::EQ:
    return equal_exprt{
      to_expr(constraint.lhs(), type, vars),
      from_integer(constraint.bound(), type)};
  }
  UNREACHABLE;
}

its_solvert::resultt its_solvert::check(
  const its_conjunctiont &premise,
  const std::vector<its_constraintt> &constraints)
{
  if(deadline.has_value() && std::chrono::steady_clock::now() >= *deadline)
    throw analysis_exceptiont{"the ITS solver's time limit is used up"};
  ++stats.queries;
  const auto ranges = [this](its_vart v) { return its.range(v); };

  // syntactic checks
  its_conjunctiont all = premise;
  bool contradiction = all.is_false();
  for(const auto &c : constraints)
  {
    if(contradiction)
      break;
    contradiction = !all.add(c);
    if(
      !contradiction && !c.is_true() &&
      c.kind() != its_constraintt::kindt::EQ &&
      premise.implies(c.negate(), ranges))
    {
      contradiction = true;
    }
  }
  if(contradiction)
  {
    ++stats.syntactic;
    return resultt::UNSATISFIABLE;
  }

  const resultt result = bit_blast(premise, constraints);
  if(result == resultt::UNKNOWN)
    ++stats.unknown;
  return result;
}

bool its_solvert::implies(
  const its_conjunctiont &premise,
  const its_constraintt &constraint)
{
  PRECONDITION(constraint.kind() != its_constraintt::kindt::EQ);
  if(constraint.is_true())
    return true;
  if(constraint.is_false())
    return check(premise, {}) == resultt::UNSATISFIABLE;
  return check(premise, {constraint.negate()}) == resultt::UNSATISFIABLE;
}

std::optional<mp_integer>
its_solvert::fixed_value(const its_conjunctiont &premise, its_vart v)
{
  ++stats.queries;
  const its_polynomialt p = its_polynomialt::variable(v);
  const its_intervalt known =
    premise.bounds(p, [this](its_vart x) { return its.range(x); });
  if(known.lower.has_value() && known.lower == known.upper)
  {
    ++stats.syntactic;
    return known.lower;
  }

  // a model, then no model with a different value; the (redundant)
  // constraint v >= lower ensures that v is part of the query
  const its_intervalt range = its.range(v);
  if(!range.lower.has_value())
    return {};
  std::map<its_vart, mp_integer> model;
  const its_constraintt in_range =
    its_constraintt::ge(p, its_polynomialt::constant(*range.lower));
  if(bit_blast(premise, {in_range}, &model) != resultt::SATISFIABLE)
    return {};
  const auto value = model.find(v);
  if(value == model.end())
    return {};
  const its_polynomialt c = its_polynomialt::constant(value->second);
  if(
    check(premise, {its_constraintt::lt(p, c)}) == resultt::UNSATISFIABLE &&
    check(premise, {its_constraintt::gt(p, c)}) == resultt::UNSATISFIABLE)
  {
    return value->second;
  }
  return {};
}

its_solvert::resultt its_solvert::bit_blast(
  const its_conjunctiont &premise,
  const std::vector<its_constraintt> &constraints,
  std::map<its_vart, mp_integer> *model)
{
  if(deadline.has_value() && std::chrono::steady_clock::now() >= *deadline)
    throw analysis_exceptiont{"the ITS solver's time limit is used up"};
  // the width needed by the constraints to be checked, which must all be
  // encoded, and by the premise constraints that can be encoded
  std::size_t width = 2;
  for(const auto &c : constraints)
  {
    if(c.is_true() || c.is_false())
      continue;
    const auto w = width_of(c.lhs(), c.bound());
    if(!w.has_value() || *w > max_width)
      return resultt::UNKNOWN;
    width = std::max(width, *w);
  }
  // the premise constraints connected to the checked ones by shared
  // variables; dropping the others, and non-linear ones, only weakens the
  // premise
  std::set<its_vart> relevant;
  for(const auto &c : constraints)
    c.lhs().collect_variables(relevant);
  std::vector<its_constraintt> candidates;
  for(const auto &c : premise.constraints())
  {
    if(!c.is_true() && c.lhs().is_linear())
      candidates.push_back(c);
  }
  std::vector<bool> taken(candidates.size(), false);
  for(bool changed = true; changed;)
  {
    changed = false;
    for(std::size_t i = 0; i < candidates.size(); ++i)
    {
      if(taken[i])
        continue;
      const std::set<its_vart> vars = candidates[i].lhs().variables();
      const bool connected =
        relevant.empty() ||
        std::any_of(
          vars.begin(),
          vars.end(),
          [&relevant](its_vart v) { return relevant.count(v) != 0; });
      if(!connected)
        continue;
      taken[i] = true;
      relevant.insert(vars.begin(), vars.end());
      changed = true;
    }
  }
  std::vector<its_constraintt> premises;
  for(std::size_t i = 0; i < candidates.size(); ++i)
  {
    if(!taken[i])
      continue;
    const its_constraintt &c = candidates[i];
    const auto w = width_of(c.lhs(), c.bound());
    if(!w.has_value() || *w > max_width)
      continue;
    width = std::max(width, *w);
    premises.push_back(c);
  }

  // identical queries recur (e.g. guard checks on parallel transitions)
  std::string key;
  if(model == nullptr)
  {
    const auto index = [](its_vart v) { return std::to_string(v); };
    for(const auto &c : premises)
      key += c.to_string(index) + ";";
    key += "|";
    for(const auto &c : constraints)
      key += c.to_string(index) + ";";
    const auto cached = cache.find(key);
    if(cached != cache.end())
    {
      ++stats.cached;
      return cached->second;
    }
  }

  const signedbv_typet type{width};
  std::set<its_vart> vars;
  exprt::operandst conjuncts;
  for(const auto &c : premises)
    conjuncts.push_back(to_expr(c, type, vars));
  for(const auto &c : constraints)
    conjuncts.push_back(to_expr(c, type, vars));
  for(const its_vart v : vars)
  {
    const its_intervalt range = its.range(v);
    const symbol_exprt symbol{"its_solver::v" + std::to_string(v), type};
    if(range.lower.has_value())
    {
      conjuncts.push_back(
        binary_relation_exprt{symbol, ID_ge, from_integer(*range.lower, type)});
    }
    if(range.upper.has_value())
    {
      conjuncts.push_back(
        binary_relation_exprt{symbol, ID_le, from_integer(*range.upper, type)});
    }
  }

  ++stats.sat_calls;
  const auto start = std::chrono::steady_clock::now();
  symbol_tablet symbol_table;
  const namespacet ns{symbol_table};
  null_message_handlert null_message_handler;
  satcheck_no_simplifiert satcheck{null_message_handler};
  if(time_limit_seconds > 0)
    satcheck.set_time_limit_seconds(time_limit_seconds);
  boolbvt solver{ns, satcheck, null_message_handler};
  solver.set_to_true(conjunction(conjuncts));
  const decision_proceduret::resultt dec = solver();
  stats.sat_time += std::chrono::steady_clock::now() - start;

  resultt result = resultt::UNKNOWN;
  switch(dec)
  {
  case decision_proceduret::resultt::D_SATISFIABLE:
    if(model != nullptr)
    {
      for(const its_vart v : vars)
      {
        const exprt value =
          solver.get(symbol_exprt{"its_solver::v" + std::to_string(v), type});
        const auto integer = numeric_cast<mp_integer>(value);
        if(integer.has_value())
          model->emplace(v, *integer);
      }
    }
    result = resultt::SATISFIABLE;
    break;
  case decision_proceduret::resultt::D_UNSATISFIABLE:
    result = resultt::UNSATISFIABLE;
    break;
  case decision_proceduret::resultt::D_ERROR:
    messaget{message_handler}.debug()
      << "ITS solver: SAT back end gave no answer (width " << width << ")"
      << messaget::eom;
    break;
  }
  if(model == nullptr)
    cache.emplace(std::move(key), result);
  return result;
}
