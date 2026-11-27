/*******************************************************************\

Module: Integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Integer transition systems

#include "its.h"

#include <algorithm>
#include <ostream>
#include <sstream>

/// \return floor(a / b) for b > 0
static mp_integer floor_div(const mp_integer &a, const mp_integer &b)
{
  PRECONDITION(b > 0);
  mp_integer q = a / b;
  if(q * b > a)
    q -= 1;
  return q;
}

/// \return ceil(a / b) for b > 0
static mp_integer ceil_div(const mp_integer &a, const mp_integer &b)
{
  PRECONDITION(b > 0);
  mp_integer q = a / b;
  if(q * b < a)
    q += 1;
  return q;
}

its_polynomialt its_polynomialt::constant(const mp_integer &value)
{
  its_polynomialt result;
  if(value != 0)
    result.term_map.emplace(monomialt{}, value);
  return result;
}

its_polynomialt its_polynomialt::variable(its_vart variable)
{
  its_polynomialt result;
  result.term_map.emplace(monomialt{{variable, 1}}, mp_integer{1});
  return result;
}

bool its_polynomialt::is_constant() const
{
  return term_map.empty() ||
         (term_map.size() == 1 && term_map.begin()->first.empty());
}

std::optional<mp_integer> its_polynomialt::constant_value() const
{
  if(!is_constant())
    return {};
  return constant_term();
}

mp_integer its_polynomialt::constant_term() const
{
  auto it = term_map.find(monomialt{});
  return it == term_map.end() ? mp_integer{0} : it->second;
}

its_polynomialt its_polynomialt::non_constant_part() const
{
  its_polynomialt result = *this;
  result.term_map.erase(monomialt{});
  return result;
}

std::size_t its_polynomialt::degree() const
{
  std::size_t result = 0;
  for(const auto &term : term_map)
  {
    std::size_t d = 0;
    for(const auto &factor : term.first)
      d += factor.second;
    result = std::max(result, d);
  }
  return result;
}

std::optional<its_vart> its_polynomialt::as_scaled_variable() const
{
  if(term_map.size() != 1)
    return {};
  const monomialt &monomial = term_map.begin()->first;
  if(monomial.size() != 1 || monomial.begin()->second != 1)
    return {};
  return monomial.begin()->first;
}

void its_polynomialt::collect_variables(std::set<its_vart> &dest) const
{
  for(const auto &term : term_map)
    for(const auto &factor : term.first)
      dest.insert(factor.first);
}

std::set<its_vart> its_polynomialt::variables() const
{
  std::set<its_vart> result;
  collect_variables(result);
  return result;
}

bool its_polynomialt::depends_on(its_vart v) const
{
  for(const auto &term : term_map)
    if(term.first.count(v) != 0)
      return true;
  return false;
}

void its_polynomialt::add_term(
  const monomialt &monomial,
  const mp_integer &coefficient)
{
  if(coefficient == 0)
    return;
  auto entry = term_map.emplace(monomial, coefficient);
  if(!entry.second)
  {
    entry.first->second += coefficient;
    if(entry.first->second == 0)
      term_map.erase(entry.first);
  }
}

its_polynomialt its_polynomialt::substitute(
  const std::map<its_vart, its_polynomialt> &substitution) const
{
  its_polynomialt result;
  for(const auto &term : term_map)
  {
    its_polynomialt product = constant(term.second);
    monomialt kept;
    for(const auto &factor : term.first)
    {
      auto it = substitution.find(factor.first);
      if(it == substitution.end())
      {
        kept.emplace(factor);
        continue;
      }
      for(std::size_t i = 0; i < factor.second; ++i)
        product *= it->second;
    }
    if(!kept.empty())
    {
      its_polynomialt kept_poly;
      kept_poly.term_map.emplace(kept, mp_integer{1});
      product *= kept_poly;
    }
    result += product;
  }
  return result;
}

its_polynomialt its_polynomialt::rename(
  const std::vector<std::optional<its_vart>> &renaming) const
{
  its_polynomialt result;
  for(const auto &term : term_map)
  {
    monomialt renamed;
    for(const auto &factor : term.first)
    {
      PRECONDITION(factor.first < renaming.size());
      const auto &target = renaming[factor.first];
      PRECONDITION(target.has_value());
      renamed[*target] += factor.second;
    }
    result.add_term(renamed, term.second);
  }
  return result;
}

mp_integer its_polynomialt::content() const
{
  mp_integer result = 0;
  for(const auto &term : term_map)
  {
    if(term.first.empty())
      continue;
    result = result == 0 ? term.second : gcd(result, term.second);
  }
  if(result < 0)
    result.negate();
  return result;
}

its_polynomialt &its_polynomialt::operator+=(const its_polynomialt &other)
{
  for(const auto &term : other.term_map)
    add_term(term.first, term.second);
  return *this;
}

its_polynomialt &its_polynomialt::operator-=(const its_polynomialt &other)
{
  for(const auto &term : other.term_map)
    add_term(term.first, -term.second);
  return *this;
}

its_polynomialt &its_polynomialt::operator*=(const its_polynomialt &other)
{
  its_polynomialt result;
  for(const auto &a : term_map)
    for(const auto &b : other.term_map)
    {
      monomialt monomial = a.first;
      for(const auto &factor : b.first)
        monomial[factor.first] += factor.second;
      result.add_term(monomial, a.second * b.second);
    }
  *this = std::move(result);
  return *this;
}

its_polynomialt &its_polynomialt::operator*=(const mp_integer &factor)
{
  if(factor == 0)
  {
    term_map.clear();
    return *this;
  }
  for(auto &term : term_map)
    term.second *= factor;
  return *this;
}

its_polynomialt its_polynomialt::operator-() const
{
  its_polynomialt result = *this;
  for(auto &term : result.term_map)
    term.second.negate();
  return result;
}

its_polynomialt &its_polynomialt::divide_exact(const mp_integer &divisor)
{
  PRECONDITION(divisor != 0);
  for(auto &term : term_map)
  {
    PRECONDITION(term.second % divisor == 0);
    term.second /= divisor;
  }
  return *this;
}

int its_polynomialt::compare(const its_polynomialt &other) const
{
  if(term_map < other.term_map)
    return -1;
  if(other.term_map < term_map)
    return 1;
  return 0;
}

std::string its_polynomialt::to_string(
  const std::function<std::string(its_vart)> &name) const
{
  if(term_map.empty())
    return "0";

  std::ostringstream out;
  bool first = true;
  auto print_term = [&](const monomialt &monomial, const mp_integer &c)
  {
    mp_integer abs_c = c;
    if(c < 0)
      abs_c.negate();
    if(first)
      out << (c < 0 ? "-" : "");
    else
      out << (c < 0 ? " - " : " + ");
    first = false;
    bool need_star = false;
    if(monomial.empty() || abs_c != 1)
    {
      out << abs_c;
      need_star = true;
    }
    for(const auto &factor : monomial)
    {
      if(need_star)
        out << '*';
      out << name(factor.first);
      if(factor.second != 1)
        out << '^' << factor.second;
      need_star = true;
    }
  };
  // terms of higher degree first, the constant last
  std::vector<std::pair<std::size_t, const termst::value_type *>> ordered;
  for(const auto &term : term_map)
  {
    std::size_t d = 0;
    for(const auto &factor : term.first)
      d += factor.second;
    ordered.emplace_back(d, &term);
  }
  std::stable_sort(
    ordered.begin(),
    ordered.end(),
    [](const auto &a, const auto &b) { return a.first > b.first; });
  for(const auto &entry : ordered)
    print_term(entry.second->first, entry.second->second);
  return out.str();
}

its_polynomialt operator+(its_polynomialt a, const its_polynomialt &b)
{
  a += b;
  return a;
}

its_polynomialt operator-(its_polynomialt a, const its_polynomialt &b)
{
  a -= b;
  return a;
}

its_polynomialt operator*(its_polynomialt a, const its_polynomialt &b)
{
  a *= b;
  return a;
}

its_constraintt::its_constraintt(
  kindt kind,
  its_polynomialt lhs,
  mp_integer bound)
  : kind_(kind), lhs_(std::move(lhs)), bound_(std::move(bound))
{
}

its_constraintt its_constraintt::normalise(its_polynomialt p, bool equality)
{
  const mp_integer c = p.constant_term();
  its_polynomialt q = p.non_constant_part();
  if(q.is_zero())
  {
    const bool holds = equality ? c == 0 : c >= 0;
    return its_constraintt{
      holds ? kindt::TRUE : kindt::FALSE, its_polynomialt{}, mp_integer{0}};
  }

  // p = q + c; make the leading coefficient of q positive
  const bool negative = q.terms().begin()->second < 0;
  mp_integer bound = c;
  if(negative)
    q = -q;
  else
    bound.negate();
  // now: equality: q = bound; otherwise: q >= bound if !negative, else
  // q <= bound
  const mp_integer g = q.content();
  q.divide_exact(g);
  if(equality)
  {
    if(bound % g != 0)
      return its_constraintt{kindt::FALSE, its_polynomialt{}, mp_integer{0}};
    return its_constraintt{kindt::EQ, std::move(q), bound / g};
  }
  if(negative)
    return its_constraintt{kindt::LE, std::move(q), floor_div(bound, g)};
  else
    return its_constraintt{kindt::GE, std::move(q), ceil_div(bound, g)};
}

its_constraintt
its_constraintt::ge(const its_polynomialt &p, const its_polynomialt &q)
{
  return normalise(p - q, false);
}

its_constraintt
its_constraintt::gt(const its_polynomialt &p, const its_polynomialt &q)
{
  return normalise(p - q - its_polynomialt::constant(1), false);
}

its_constraintt
its_constraintt::le(const its_polynomialt &p, const its_polynomialt &q)
{
  return normalise(q - p, false);
}

its_constraintt
its_constraintt::lt(const its_polynomialt &p, const its_polynomialt &q)
{
  return normalise(q - p - its_polynomialt::constant(1), false);
}

its_constraintt
its_constraintt::eq(const its_polynomialt &p, const its_polynomialt &q)
{
  return normalise(p - q, true);
}

std::pair<its_polynomialt, bool> its_constraintt::as_zero_comparison() const
{
  const its_polynomialt b = its_polynomialt::constant(bound_);
  switch(kind_)
  {
  case kindt::GE:
    return {lhs_ - b, false};
  case kindt::LE:
    return {b - lhs_, false};
  case kindt::EQ:
    return {lhs_ - b, true};
  case kindt::TRUE:
  case kindt::FALSE:
    break;
  }
  UNREACHABLE;
}

its_constraintt its_constraintt::negate() const
{
  switch(kind_)
  {
  case kindt::GE:
    return lt(lhs_, its_polynomialt::constant(bound_));
  case kindt::LE:
    return gt(lhs_, its_polynomialt::constant(bound_));
  case kindt::TRUE:
    return its_constraintt{kindt::FALSE, its_polynomialt{}, mp_integer{0}};
  case kindt::FALSE:
    return its_constraintt{kindt::TRUE, its_polynomialt{}, mp_integer{0}};
  case kindt::EQ:
    break;
  }
  UNREACHABLE;
}

its_constraintt its_constraintt::substitute(
  const std::map<its_vart, its_polynomialt> &substitution) const
{
  if(is_true() || is_false())
    return *this;
  auto zero = as_zero_comparison();
  return normalise(zero.first.substitute(substitution), zero.second);
}

its_constraintt its_constraintt::rename(
  const std::vector<std::optional<its_vart>> &renaming) const
{
  if(is_true() || is_false())
    return *this;
  auto zero = as_zero_comparison();
  return normalise(zero.first.rename(renaming), zero.second);
}

int its_constraintt::compare(const its_constraintt &other) const
{
  if(kind_ != other.kind_)
    return kind_ < other.kind_ ? -1 : 1;
  int c = lhs_.compare(other.lhs_);
  if(c != 0)
    return c;
  if(bound_ != other.bound_)
    return bound_ < other.bound_ ? -1 : 1;
  return 0;
}

std::string its_constraintt::to_string(
  const std::function<std::string(its_vart)> &name) const
{
  switch(kind_)
  {
  case kindt::TRUE:
    return "true";
  case kindt::FALSE:
    return "false";
  case kindt::GE:
    return lhs_.to_string(name) + " >= " + integer2string(bound_);
  case kindt::LE:
    return lhs_.to_string(name) + " <= " + integer2string(bound_);
  case kindt::EQ:
    return lhs_.to_string(name) + " = " + integer2string(bound_);
  }
  UNREACHABLE;
}

bool its_conjunctiont::add(const its_constraintt &constraint)
{
  if(infeasible)
    return false;
  switch(constraint.kind())
  {
  case its_constraintt::kindt::TRUE:
    return true;
  case its_constraintt::kindt::FALSE:
    infeasible = true;
    intervals.clear();
    return false;
  case its_constraintt::kindt::GE:
  case its_constraintt::kindt::LE:
  case its_constraintt::kindt::EQ:
    break;
  }

  its_intervalt &interval = intervals[constraint.lhs()];
  const auto kind = constraint.kind();
  const mp_integer &b = constraint.bound();
  if(kind != its_constraintt::kindt::LE)
  {
    if(!interval.lower.has_value() || *interval.lower < b)
      interval.lower = b;
  }
  if(kind != its_constraintt::kindt::GE)
  {
    if(!interval.upper.has_value() || *interval.upper > b)
      interval.upper = b;
  }
  if(interval.is_empty())
  {
    infeasible = true;
    intervals.clear();
    return false;
  }
  return true;
}

bool its_conjunctiont::add(const its_conjunctiont &other)
{
  if(other.infeasible)
  {
    infeasible = true;
    intervals.clear();
    return false;
  }
  for(const auto &c : other.constraints())
    if(!add(c))
      return false;
  return !infeasible;
}

std::vector<its_constraintt> its_conjunctiont::constraints() const
{
  std::vector<its_constraintt> result;
  if(infeasible)
  {
    result.push_back(
      its_constraintt::ge(its_polynomialt{}, its_polynomialt::constant(1)));
    return result;
  }
  for(const auto &entry : intervals)
  {
    const auto &interval = entry.second;
    if(
      interval.lower.has_value() &&
      interval == its_intervalt{interval.lower, interval.lower})
    {
      result.push_back(its_constraintt::eq(
        entry.first, its_polynomialt::constant(*interval.lower)));
      continue;
    }
    if(interval.lower.has_value())
      result.push_back(its_constraintt::ge(
        entry.first, its_polynomialt::constant(*interval.lower)));
    if(interval.upper.has_value())
      result.push_back(its_constraintt::le(
        entry.first, its_polynomialt::constant(*interval.upper)));
  }
  return result;
}

its_intervalt its_conjunctiont::interval(const its_polynomialt &lhs) const
{
  auto it = intervals.find(lhs);
  if(it == intervals.end())
    return {};
  return it->second;
}

/// Intersection of two intervals.
static its_intervalt intersect(const its_intervalt &a, const its_intervalt &b)
{
  its_intervalt result = a;
  if(b.lower.has_value() && (!result.lower || *result.lower < *b.lower))
    result.lower = b.lower;
  if(b.upper.has_value() && (!result.upper || *result.upper > *b.upper))
    result.upper = b.upper;
  return result;
}

/// \return \p factor times \p a
static its_intervalt scale(const its_intervalt &a, const mp_integer &factor)
{
  its_intervalt result;
  if(factor >= 0)
  {
    if(a.lower)
      result.lower = *a.lower * factor;
    if(a.upper)
      result.upper = *a.upper * factor;
  }
  else
  {
    if(a.upper)
      result.lower = *a.upper * factor;
    if(a.lower)
      result.upper = *a.lower * factor;
  }
  return result;
}

/// Product of two intervals; precise if both are bounded, otherwise only
/// non-negativity is propagated.
static its_intervalt multiply(const its_intervalt &a, const its_intervalt &b)
{
  if(a.lower && a.upper && b.lower && b.upper)
  {
    std::vector<mp_integer> products{
      *a.lower * *b.lower,
      *a.lower * *b.upper,
      *a.upper * *b.lower,
      *a.upper * *b.upper};
    return its_intervalt{
      *std::min_element(products.begin(), products.end()),
      *std::max_element(products.begin(), products.end())};
  }
  its_intervalt result;
  if(a.lower && *a.lower >= 0 && b.lower && *b.lower >= 0)
  {
    result.lower = *a.lower * *b.lower;
    if(a.upper && b.upper)
      result.upper = *a.upper * *b.upper;
  }
  return result;
}

its_intervalt its_conjunctiont::bounds(
  const its_polynomialt &p,
  const std::function<its_intervalt(its_vart)> &ranges) const
{
  if(infeasible)
    return its_intervalt{mp_integer{1}, mp_integer{0}};

  const mp_integer c = p.constant_term();
  const its_polynomialt q = p.non_constant_part();
  if(q.is_zero())
    return its_intervalt{c, c};

  // interval arithmetic over the terms
  its_intervalt sum{mp_integer{0}, mp_integer{0}};
  for(const auto &term : q.terms())
  {
    its_intervalt product{mp_integer{1}, mp_integer{1}};
    for(const auto &factor : term.first)
    {
      const its_polynomialt v = its_polynomialt::variable(factor.first);
      const its_intervalt range = intersect(ranges(factor.first), interval(v));
      its_intervalt power{mp_integer{1}, mp_integer{1}};
      for(std::size_t i = 0; i < factor.second; ++i)
        power = multiply(power, range);
      if(factor.second % 2 == 0 && !power.lower.has_value())
        power.lower = 0;
      product = multiply(product, power);
    }
    const its_intervalt scaled = scale(product, term.second);
    sum.lower = sum.lower && scaled.lower
                  ? std::optional<mp_integer>{*sum.lower + *scaled.lower}
                  : std::nullopt;
    sum.upper = sum.upper && scaled.upper
                  ? std::optional<mp_integer>{*sum.upper + *scaled.upper}
                  : std::nullopt;
  }

  // the interval of the normalised left-hand side, if known
  const bool negative = q.terms().begin()->second < 0;
  const mp_integer g = q.content();
  its_polynomialt normalised = negative ? -q : q;
  normalised.divide_exact(g);
  const its_intervalt known = interval(normalised);
  const its_intervalt from_guard = scale(known, negative ? -g : g);
  its_intervalt result = intersect(sum, from_guard);
  if(result.lower)
    *result.lower += c;
  if(result.upper)
    *result.upper += c;
  return result;
}

bool its_conjunctiont::implies(
  const its_constraintt &constraint,
  const std::function<its_intervalt(its_vart)> &ranges) const
{
  if(infeasible || constraint.is_true())
    return true;
  if(constraint.is_false())
    return false;
  const its_intervalt b = bounds(constraint.lhs(), ranges);
  if(b.is_empty())
    return true;
  switch(constraint.kind())
  {
  case its_constraintt::kindt::GE:
    return b.lower && *b.lower >= constraint.bound();
  case its_constraintt::kindt::LE:
    return b.upper && *b.upper <= constraint.bound();
  case its_constraintt::kindt::EQ:
    return b.lower && b.upper && *b.lower == constraint.bound() &&
           *b.upper == constraint.bound();
  case its_constraintt::kindt::TRUE:
  case its_constraintt::kindt::FALSE:
    break;
  }
  UNREACHABLE;
}

bool its_conjunctiont::depends_on(its_vart v) const
{
  for(const auto &entry : intervals)
    if(entry.first.depends_on(v))
      return true;
  return false;
}

bool its_conjunctiont::project_univariate(its_vart v)
{
  const its_polynomialt pv = its_polynomialt::variable(v);
  for(const auto &entry : intervals)
    if(entry.first != pv && entry.first.depends_on(v))
      return false;
  intervals.erase(pv);
  return true;
}

void its_conjunctiont::collect_variables(std::set<its_vart> &dest) const
{
  for(const auto &entry : intervals)
    entry.first.collect_variables(dest);
}

its_conjunctiont its_conjunctiont::substitute(
  const std::map<its_vart, its_polynomialt> &substitution) const
{
  its_conjunctiont result;
  if(infeasible)
  {
    result.infeasible = true;
    return result;
  }
  for(const auto &c : constraints())
    result.add(c.substitute(substitution));
  return result;
}

its_conjunctiont its_conjunctiont::rename(
  const std::vector<std::optional<its_vart>> &renaming) const
{
  its_conjunctiont result;
  if(infeasible)
  {
    result.infeasible = true;
    return result;
  }
  for(const auto &c : constraints())
    result.add(c.rename(renaming));
  return result;
}

std::string its_conjunctiont::to_string(
  const std::function<std::string(its_vart)> &name) const
{
  if(infeasible)
    return "false";
  if(intervals.empty())
    return "true";
  std::string result;
  for(const auto &c : constraints())
  {
    if(!result.empty())
      result += " && ";
    result += c.to_string(name);
  }
  return result;
}

bool its_reasont::is_precision_loss() const
{
  switch(kind)
  {
  case kindt::UNINITIALISED:
  case kindt::NONDET:
  case kindt::EXTERNAL:
  case kindt::AUXILIARY:
    return false;
  case kindt::CALL:
  case kindt::POINTER:
  case kindt::ARRAY:
  case kindt::FLOAT:
  case kindt::BITWISE:
  case kindt::MEMORY_WRITE:
  case kindt::CASE_SPLIT_LIMIT:
  case kindt::UNSUPPORTED:
    return true;
  }
  UNREACHABLE;
}

bool its_reasont::operator<(const its_reasont &other) const
{
  if(kind != other.kind)
    return kind < other.kind;
  if(goto_location_number != other.goto_location_number)
    return goto_location_number < other.goto_location_number;
  if(branch_taken != other.branch_taken)
    return branch_taken < other.branch_taken;
  return description < other.description;
}

bool its_reasont::operator==(const its_reasont &other) const
{
  return kind == other.kind &&
         goto_location_number == other.goto_location_number &&
         branch_taken == other.branch_taken && description == other.description;
}

std::string to_string(its_reasont::kindt kind)
{
  switch(kind)
  {
  case its_reasont::kindt::UNINITIALISED:
    return "uninitialised";
  case its_reasont::kindt::NONDET:
    return "nondet";
  case its_reasont::kindt::AUXILIARY:
    return "auxiliary";
  case its_reasont::kindt::EXTERNAL:
    return "external";
  case its_reasont::kindt::CALL:
    return "call";
  case its_reasont::kindt::POINTER:
    return "pointer";
  case its_reasont::kindt::ARRAY:
    return "array";
  case its_reasont::kindt::FLOAT:
    return "float";
  case its_reasont::kindt::BITWISE:
    return "bitwise";
  case its_reasont::kindt::MEMORY_WRITE:
    return "memory write";
  case its_reasont::kindt::CASE_SPLIT_LIMIT:
    return "case-split limit";
  case its_reasont::kindt::UNSUPPORTED:
    return "unsupported";
  }
  UNREACHABLE;
}

bool its_side_conditiont::operator<(const its_side_conditiont &other) const
{
  if(goto_location_number != other.goto_location_number)
    return goto_location_number < other.goto_location_number;
  if(kind != other.kind)
    return kind < other.kind;
  int c = constraint.compare(other.constraint);
  if(c != 0)
    return c < 0;
  return description < other.description;
}

std::string to_string(its_side_conditiont::kindt kind)
{
  switch(kind)
  {
  case its_side_conditiont::kindt::SIGNED_OVERFLOW:
    return "signed overflow";
  case its_side_conditiont::kindt::UNSIGNED_OVERFLOW:
    return "unsigned overflow";
  case its_side_conditiont::kindt::CONVERSION:
    return "conversion";
  }
  UNREACHABLE;
}

bool its_assumptiont::is_optimistic() const
{
  switch(kind)
  {
  case kindt::VALID_POINTER:
    return false;
  case kindt::STRICT_ALIASING:
  case kindt::NO_ALIAS:
    return true;
  }
  UNREACHABLE;
}

bool its_assumptiont::operator<(const its_assumptiont &other) const
{
  if(goto_location_number != other.goto_location_number)
    return goto_location_number < other.goto_location_number;
  if(kind != other.kind)
    return kind < other.kind;
  if(description != other.description)
    return description < other.description;
  if(all_variables != other.all_variables)
    return all_variables < other.all_variables;
  return variables < other.variables;
}

std::string to_string(its_assumptiont::kindt kind)
{
  switch(kind)
  {
  case its_assumptiont::kindt::VALID_POINTER:
    return "valid pointer";
  case its_assumptiont::kindt::STRICT_ALIASING:
    return "strict aliasing";
  case its_assumptiont::kindt::NO_ALIAS:
    return "no alias";
  }
  UNREACHABLE;
}

its_polynomialt its_transition_infot::post_value(its_vart v) const
{
  auto it = update.find(v);
  if(it == update.end())
    return its_polynomialt::variable(v);
  return it->second;
}

void its_statisticst::output(std::ostream &out) const
{
  out << "locations: " << locations << " (loop headers: " << loops
      << ", auxiliary: " << auxiliary_locations << ")\n";
  out << "transitions: " << transitions << " (" << exact_transitions
      << " exact)\n";
  out << "loops: " << loops << " (" << exact_loops << " exact)\n";
  out << "loops with exact control: " << control_exact_loops << '\n';
  out << "variables: " << program_variables << " (" << temporaries
      << " temporaries)\n";
  out << "side conditions: " << side_conditions << '\n';
  if(assumptions != 0)
  {
    out << "assumptions: " << assumptions << '\n';
    out << "exact loops with optimistic assumptions: "
        << exact_loops_with_optimistic_assumptions << '\n';
    out << "loops with exact control with optimistic assumptions: "
        << control_exact_loops_with_optimistic_assumptions << '\n';
  }
  for(const auto &entry : reasons)
    out << "reason " << to_string(entry.first) << ": " << entry.second << '\n';
}

its_locationt itst::add_location(its_location_infot info)
{
  PRECONDITION(location_index.count(info.name) == 0);
  const its_locationt l = location_infos.size();
  location_index.emplace(info.name, l);
  location_infos.push_back(std::move(info));
  return l;
}

its_vart itst::add_variable(its_variable_infot info)
{
  PRECONDITION(!info.name.empty());
  PRECONDITION(variable_index.count(info.name) == 0);
  const its_vart v = variable_infos.size();
  variable_index.emplace(info.name, v);
  variable_infos.push_back(std::move(info));
  return v;
}

its_vart itst::add_temporary(its_reasont reason, its_intervalt range)
{
  irep_idt name;
  do
  {
    name = "tmp" + std::to_string(++next_temporary);
  } while(variable_index.count(name) != 0);

  its_variable_infot info;
  info.kind = its_variable_infot::kindt::TEMPORARY;
  info.name = name;
  info.range = std::move(range);
  info.reason = std::move(reason);
  return add_variable(std::move(info));
}

its_transitiont itst::add_transition(its_transition_infot info)
{
  PRECONDITION(info.source < location_infos.size());
  PRECONDITION(info.target < location_infos.size());
  for(const auto &entry : info.update)
  {
    PRECONDITION(entry.first < variable_infos.size());
    PRECONDITION(!variable_infos[entry.first].is_temporary());
  }
  const its_transitiont t = transition_infos.size();
  transition_infos.push_back(std::move(info));
  return t;
}

std::optional<its_vart> itst::find_variable(const irep_idt &name) const
{
  auto it = variable_index.find(name);
  if(it == variable_index.end())
    return {};
  return it->second;
}

std::optional<its_locationt> itst::find_location(const irep_idt &name) const
{
  auto it = location_index.find(name);
  if(it == location_index.end())
    return {};
  return it->second;
}

std::vector<its_vart> itst::state_variables() const
{
  std::vector<its_vart> result;
  for(its_vart v = 0; v < variable_infos.size(); ++v)
    if(!variable_infos[v].is_temporary())
      result.push_back(v);
  return result;
}

std::vector<std::string> itst::check_well_formed() const
{
  std::vector<std::string> errors;
  if(!entry_location.has_value())
  {
    errors.push_back("no entry location");
    return errors;
  }
  for(std::size_t t = 0; t < transition_infos.size(); ++t)
  {
    const auto &info = transition_infos[t];
    const std::string tname = "transition " + std::to_string(t);
    if(info.source >= location_infos.size())
      errors.push_back(tname + ": invalid source location");
    if(info.target >= location_infos.size())
      errors.push_back(tname + ": invalid target location");
    if(info.target == *entry_location)
      errors.push_back(tname + ": enters the entry location");
    if(info.guard.is_false())
      errors.push_back(tname + ": guard is false");
    std::set<its_vart> vars;
    info.guard.collect_variables(vars);
    info.cost.collect_variables(vars);
    for(const auto &entry : info.update)
    {
      vars.insert(entry.first);
      entry.second.collect_variables(vars);
      if(
        entry.first < variable_infos.size() &&
        variable_infos[entry.first].is_temporary())
      {
        errors.push_back(tname + ": updates a temporary");
      }
    }
    for(const auto &side : info.side_conditions)
    {
      if(!side.constraint.is_true() && !side.constraint.is_false())
        side.constraint.lhs().collect_variables(vars);
    }
    for(const auto &assumption : info.assumptions)
      vars.insert(assumption.variables.begin(), assumption.variables.end());
    for(const auto v : vars)
      if(v >= variable_infos.size())
        errors.push_back(tname + ": invalid variable");
  }
  return errors;
}

bool itst::is_range_bound(const its_constraintt &constraint) const
{
  if(constraint.is_true() || constraint.is_false())
    return false;
  const auto v = constraint.lhs().as_scaled_variable();
  if(!v.has_value() || constraint.lhs() != its_polynomialt::variable(*v))
    return false;
  const auto &info = variable_infos[*v];
  if(
    !info.is_temporary() || !info.reason.has_value() ||
    info.reason->kind != its_reasont::kindt::AUXILIARY)
  {
    return false;
  }
  const auto &range = info.range;
  switch(constraint.kind())
  {
  case its_constraintt::kindt::GE:
    return range.lower.has_value() && constraint.bound() <= *range.lower;
  case its_constraintt::kindt::LE:
    return range.upper.has_value() && constraint.bound() >= *range.upper;
  case its_constraintt::kindt::EQ:
    return range.lower.has_value() && range.upper.has_value() &&
           *range.lower == constraint.bound() &&
           *range.upper == constraint.bound();
  case its_constraintt::kindt::TRUE:
  case its_constraintt::kindt::FALSE:
    break;
  }
  return false;
}

void itst::remove_irrelevant_variables()
{
  const std::size_t n = variable_infos.size();
  std::vector<bool> relevant(n, false);
  std::vector<its_vart> worklist;
  auto mark = [&](its_vart v)
  {
    if(!relevant[v])
    {
      relevant[v] = true;
      worklist.push_back(v);
    }
  };

  // An equation that mentions auxiliary temporaries that occur in no other
  // constraint of the guard (except bounds within their range) is a
  // definition: by the invariant of its_reasont::kindt::AUXILIARY it is
  // satisfiable for all values of its other variables, so it only matters
  // if one of its auxiliary temporaries does. A program condition on the
  // result of an encoded operation mentions the same temporaries, which
  // then occur twice.
  std::map<its_vart, std::set<its_vart>> definitions;
  auto is_auxiliary = [this](its_vart v)
  {
    const auto &info = variable_infos[v];
    return info.is_temporary() && info.reason.has_value() &&
           info.reason->kind == its_reasont::kindt::AUXILIARY;
  };
  for(const auto &info : transition_infos)
  {
    const auto constraints = info.guard.constraints();
    std::map<its_vart, std::size_t> occurrences;
    for(const auto &c : constraints)
    {
      if(c.is_true() || c.is_false() || is_range_bound(c))
        continue;
      for(const auto v : c.lhs().variables())
        if(is_auxiliary(v))
          ++occurrences[v];
    }
    std::set<its_vart> vars;
    for(const auto &c : constraints)
    {
      if(c.is_true() || c.is_false() || is_range_bound(c))
        continue;
      const std::set<its_vart> cvars = c.lhs().variables();
      bool has_auxiliary = false;
      bool shared = false;
      for(const auto v : cvars)
      {
        if(is_auxiliary(v))
        {
          has_auxiliary = true;
          shared |= occurrences[v] != 1;
        }
      }
      if(c.kind() == its_constraintt::kindt::EQ && has_auxiliary && !shared)
      {
        for(const auto v : cvars)
          if(is_auxiliary(v))
            definitions[v].insert(cvars.begin(), cvars.end());
      }
      else
        vars.insert(cvars.begin(), cvars.end());
    }
    info.cost.collect_variables(vars);
    for(const auto v : vars)
      mark(v);
  }
  while(!worklist.empty())
  {
    const its_vart v = worklist.back();
    worklist.pop_back();
    auto definition = definitions.find(v);
    if(definition != definitions.end())
      for(const auto w : definition->second)
        mark(w);
    if(variable_infos[v].is_temporary())
      continue;
    for(const auto &info : transition_infos)
    {
      auto it = info.update.find(v);
      if(it != info.update.end())
        for(const auto w : it->second.variables())
          mark(w);
    }
  }
  // entry values of relevant variables, and what their updates mention
  for(its_vart v = 0; v < n; ++v)
  {
    const auto &info = variable_infos[v];
    if(
      info.kind == its_variable_infot::kindt::ENTRY_VALUE &&
      info.entry_value_of.has_value() && relevant[*info.entry_value_of])
    {
      relevant[v] = true;
      for(const auto &t : transition_infos)
      {
        auto it = t.update.find(v);
        if(it != t.update.end())
          for(const auto w : it->second.variables())
            relevant[w] = true;
      }
    }
  }

  std::vector<std::optional<its_vart>> renaming(n);
  std::vector<its_variable_infot> new_infos;
  for(its_vart v = 0; v < n; ++v)
  {
    if(!relevant[v])
      continue;
    renaming[v] = new_infos.size();
    new_infos.push_back(variable_infos[v]);
  }
  for(auto &info : new_infos)
  {
    if(info.entry_value_of.has_value())
      info.entry_value_of = renaming[*info.entry_value_of];
  }

  for(auto &info : transition_infos)
  {
    std::map<its_vart, its_polynomialt> new_update;
    for(const auto &entry : info.update)
    {
      if(!renaming[entry.first].has_value())
        continue;
      new_update.emplace(*renaming[entry.first], entry.second.rename(renaming));
    }
    info.update = std::move(new_update);
    // definitions of irrelevant auxiliary temporaries are projected away
    its_conjunctiont guard;
    for(const auto &c : info.guard.constraints())
    {
      std::set<its_vart> vars;
      if(!c.is_true() && !c.is_false())
        c.lhs().collect_variables(vars);
      if(std::all_of(
           vars.begin(),
           vars.end(),
           [&renaming](its_vart v) { return renaming[v].has_value(); }))
      {
        guard.add(c.rename(renaming));
      }
    }
    if(info.guard.is_false())
      guard.add(its_constraintt::ge(
        its_polynomialt::constant(0), its_polynomialt::constant(1)));
    info.guard = std::move(guard);
    info.cost = info.cost.rename(renaming);

    std::vector<its_side_conditiont> new_side_conditions;
    for(const auto &side : info.side_conditions)
    {
      std::set<its_vart> vars;
      if(!side.constraint.is_true() && !side.constraint.is_false())
        side.constraint.lhs().collect_variables(vars);
      const bool mentions_removed = std::any_of(
        vars.begin(),
        vars.end(),
        [&renaming](its_vart v) { return !renaming[v].has_value(); });
      if(mentions_removed)
        continue;
      its_side_conditiont renamed = side;
      renamed.constraint = side.constraint.rename(renaming);
      new_side_conditions.push_back(std::move(renamed));
    }
    info.side_conditions = std::move(new_side_conditions);

    std::vector<its_assumptiont> new_assumptions;
    for(const auto &assumption : info.assumptions)
    {
      its_assumptiont renamed = assumption;
      renamed.variables.clear();
      for(const auto v : assumption.variables)
        if(renaming[v].has_value())
          renamed.variables.insert(*renaming[v]);
      if(!renamed.variables.empty() || renamed.all_variables)
        new_assumptions.push_back(std::move(renamed));
    }
    info.assumptions = std::move(new_assumptions);
  }

  variable_infos = std::move(new_infos);
  variable_index.clear();
  for(its_vart v = 0; v < variable_infos.size(); ++v)
    variable_index.emplace(variable_infos[v].name, v);
}

void itst::merge_duplicate_transitions()
{
  std::vector<its_transition_infot> result;
  for(auto &info : transition_infos)
  {
    auto same = std::find_if(
      result.begin(),
      result.end(),
      [&info](const its_transition_infot &r)
      {
        return r.source == info.source && r.target == info.target &&
               r.guard == info.guard && r.update == info.update &&
               r.cost == info.cost;
      });
    if(same == result.end())
    {
      result.push_back(std::move(info));
      continue;
    }

    std::set<its_side_conditiont> sides(
      same->side_conditions.begin(), same->side_conditions.end());
    sides.insert(info.side_conditions.begin(), info.side_conditions.end());
    same->side_conditions.assign(sides.begin(), sides.end());

    std::set<its_assumptiont> assumptions(
      same->assumptions.begin(), same->assumptions.end());
    assumptions.insert(info.assumptions.begin(), info.assumptions.end());
    same->assumptions.assign(assumptions.begin(), assumptions.end());

    std::set<its_reasont> dropped(
      same->dropped_conditions.begin(), same->dropped_conditions.end());
    dropped.insert(
      info.dropped_conditions.begin(), info.dropped_conditions.end());
    // a branch that is covered in both directions does not matter
    std::set<unsigned> both_directions;
    for(const auto &reason : dropped)
    {
      if(!reason.branch_taken.has_value() || !*reason.branch_taken)
        continue;
      its_reasont other = reason;
      other.branch_taken = false;
      if(dropped.count(other) != 0 && reason.goto_location_number.has_value())
        both_directions.insert(*reason.goto_location_number);
    }
    same->dropped_conditions.clear();
    for(const auto &reason : dropped)
    {
      if(
        reason.branch_taken.has_value() &&
        reason.goto_location_number.has_value() &&
        both_directions.count(*reason.goto_location_number) != 0)
      {
        continue;
      }
      same->dropped_conditions.push_back(reason);
    }

    same->goto_paths.insert(
      same->goto_paths.end(), info.goto_paths.begin(), info.goto_paths.end());
  }
  transition_infos = std::move(result);
}

void itst::add_range_facts()
{
  its_conjunctiont facts;
  for(its_vart v = 0; v < variable_infos.size(); ++v)
  {
    const auto &info = variable_infos[v];
    if(info.is_temporary() || !info.range.lower || *info.range.lower != 0)
      continue;
    const its_polynomialt pv = its_polynomialt::variable(v);
    facts.add(its_constraintt::ge(pv, its_polynomialt::constant(0)));
    if(info.range.upper && *info.range.upper == 1)
      facts.add(its_constraintt::le(pv, its_polynomialt::constant(1)));
  }
  for(auto &info : transition_infos)
    info.guard.add(facts);
}

void itst::project_temporaries()
{
  for(its_transitiont t = 0; t < transition_infos.size(); ++t)
  {
    auto &info = transition_infos[t];
    std::set<its_vart> used;
    info.cost.collect_variables(used);
    for(const auto &entry : info.update)
      entry.second.collect_variables(used);
    for(const auto v : temporaries_of(t))
    {
      if(used.count(v) != 0)
        continue;
      const its_intervalt interval =
        info.guard.interval(its_polynomialt::variable(v));
      if(!info.guard.project_univariate(v))
        continue;
      // the guard depended on a value that is not represented exactly,
      // unless it only stated the range of the temporary's type
      const its_intervalt &range = variable_infos[v].range;
      const bool restricts =
        (interval.lower && (!range.lower || *interval.lower > *range.lower)) ||
        (interval.upper && (!range.upper || *interval.upper < *range.upper));
      const auto &reason = variable_infos[v].reason;
      if(restricts && reason.has_value() && reason->is_precision_loss())
        info.dropped_conditions.push_back(*reason);
    }
  }
}

std::set<its_vart> itst::temporaries_of(its_transitiont t) const
{
  const auto &info = transition_infos.at(t);
  std::set<its_vart> vars;
  info.guard.collect_variables(vars);
  info.cost.collect_variables(vars);
  for(const auto &entry : info.update)
    entry.second.collect_variables(vars);
  std::set<its_vart> result;
  for(const auto v : vars)
    if(variable_infos[v].is_temporary())
      result.insert(v);
  return result;
}

bool itst::is_exact(its_transitiont t) const
{
  const auto &info = transition_infos.at(t);
  for(const auto &reason : info.dropped_conditions)
    if(reason.is_precision_loss())
      return false;
  for(const auto v : temporaries_of(t))
  {
    const auto &reason = variable_infos[v].reason;
    if(reason.has_value() && reason->is_precision_loss())
      return false;
  }
  return true;
}

std::vector<its_reasont> itst::loop_losses(its_locationt header) const
{
  PRECONDITION(
    location_infos.at(header).kind == its_location_infot::kindt::LOOP_HEADER);
  std::set<its_reasont> losses;
  for(its_transitiont t = 0; t < transition_infos.size(); ++t)
  {
    const auto &info = transition_infos[t];
    if(
      location_infos[info.source].loops.count(header) == 0 ||
      location_infos[info.target].loops.count(header) == 0)
    {
      continue;
    }
    for(const auto &reason : info.dropped_conditions)
      if(reason.is_precision_loss())
        losses.insert(reason);
    for(const auto v : temporaries_of(t))
    {
      const auto &reason = variable_infos[v].reason;
      if(reason.has_value() && reason->is_precision_loss())
        losses.insert(*reason);
    }
  }
  return {losses.begin(), losses.end()};
}

itst itst::loop_control_its(its_locationt header) const
{
  PRECONDITION(
    location_infos.at(header).kind == its_location_infot::kindt::LOOP_HEADER);
  itst loop;
  loop.function = function;
  loop.location_infos = location_infos;
  loop.location_index = location_index;
  loop.variable_infos = variable_infos;
  loop.variable_index = variable_index;
  loop.entry_location = entry_location;
  loop.exit_location = exit_location;
  for(const auto &info : transition_infos)
  {
    if(
      location_infos[info.source].loops.count(header) == 0 ||
      location_infos[info.target].loops.count(header) == 0)
    {
      continue;
    }
    loop.transition_infos.push_back(info);
    // constraints that only restate the range of a variable (such as the
    // range facts of add_range_facts) hold in every state and do not
    // affect control
    its_conjunctiont guard;
    for(const auto &c : info.guard.constraints())
    {
      const auto v = c.lhs().as_scaled_variable();
      if(v.has_value() && c.lhs() == its_polynomialt::variable(*v))
      {
        const its_intervalt &range = variable_infos[*v].range;
        if(
          (c.kind() == its_constraintt::kindt::GE && range.lower &&
           c.bound() <= *range.lower) ||
          (c.kind() == its_constraintt::kindt::LE && range.upper &&
           c.bound() >= *range.upper))
        {
          continue;
        }
      }
      guard.add(c);
    }
    loop.transition_infos.back().guard = std::move(guard);
  }
  loop.remove_irrelevant_variables();
  loop.project_temporaries();
  loop.remove_irrelevant_variables();
  loop.merge_duplicate_transitions();
  return loop;
}

std::vector<its_reasont> itst::loop_control_losses(its_locationt header) const
{
  return loop_control_its(header).all_losses();
}

std::vector<its_reasont> itst::all_losses() const
{
  const itst &loop = *this;
  std::set<its_reasont> losses;
  for(its_transitiont t = 0; t < loop.transition_infos.size(); ++t)
  {
    for(const auto &reason : loop.transition_infos[t].dropped_conditions)
      if(reason.is_precision_loss())
        losses.insert(reason);
    for(const auto v : loop.temporaries_of(t))
    {
      const auto &reason = loop.variable_infos[v].reason;
      if(reason.has_value() && reason->is_precision_loss())
        losses.insert(*reason);
    }
  }
  return {losses.begin(), losses.end()};
}

its_statisticst itst::statistics() const
{
  its_statisticst stats;
  stats.locations = location_infos.size();
  stats.transitions = transition_infos.size();
  for(const auto &info : variable_infos)
  {
    if(info.is_temporary())
      ++stats.temporaries;
    else
      ++stats.program_variables;
  }
  for(const auto &info : location_infos)
  {
    if(info.kind == its_location_infot::kindt::LOOP_HEADER)
      ++stats.loops;
    else if(info.kind == its_location_infot::kindt::AUXILIARY)
      ++stats.auxiliary_locations;
  }

  std::vector<bool> exact(transition_infos.size());
  std::set<its_vart> all_temporaries;
  for(its_transitiont t = 0; t < transition_infos.size(); ++t)
  {
    exact[t] = is_exact(t);
    if(exact[t])
      ++stats.exact_transitions;
    stats.side_conditions += transition_infos[t].side_conditions.size();
    stats.assumptions += transition_infos[t].assumptions.size();
    for(const auto &reason : transition_infos[t].dropped_conditions)
      ++stats.reasons[reason.kind];
    const auto temporaries = temporaries_of(t);
    all_temporaries.insert(temporaries.begin(), temporaries.end());
  }
  for(const auto v : all_temporaries)
  {
    if(variable_infos[v].reason.has_value())
      ++stats.reasons[variable_infos[v].reason->kind];
  }

  for(its_locationt h = 0; h < location_infos.size(); ++h)
  {
    if(location_infos[h].kind != its_location_infot::kindt::LOOP_HEADER)
      continue;
    bool loop_exact = true;
    bool optimistic = false;
    for(its_transitiont t = 0; t < transition_infos.size(); ++t)
    {
      const auto &info = transition_infos[t];
      if(
        location_infos[info.source].loops.count(h) == 0 ||
        location_infos[info.target].loops.count(h) == 0)
      {
        continue;
      }
      if(!exact[t])
      {
        loop_exact = false;
        break;
      }
      optimistic |= std::any_of(
        info.assumptions.begin(),
        info.assumptions.end(),
        [](const its_assumptiont &a) { return a.is_optimistic(); });
    }
    if(loop_exact && optimistic)
      ++stats.exact_loops_with_optimistic_assumptions;
    if(loop_exact)
      ++stats.exact_loops;
    const itst loop = loop_control_its(h);
    if(!loop_exact && !loop.all_losses().empty())
      continue;
    ++stats.control_exact_loops;
    // the optimistic assumptions that the loop's control relies on
    for(const auto &info : loop.transition_infos)
    {
      if(std::any_of(
           info.assumptions.begin(),
           info.assumptions.end(),
           [](const its_assumptiont &a) { return a.is_optimistic(); }))
      {
        ++stats.control_exact_loops_with_optimistic_assumptions;
        break;
      }
    }
  }
  return stats;
}

/// Prints a source location as "file:line" or "line N".
static std::string short_location(const source_locationt &location)
{
  if(location.get_line().empty())
    return "?";
  std::string result;
  if(!location.get_file().empty())
    result = id2string(location.get_file()) + ":";
  else
    result = "line ";
  return result + id2string(location.get_line());
}

/// Prints a list of location numbers compressed into ranges, e.g. "3-7 9".
static std::string
print_location_numbers(const std::vector<unsigned> &location_numbers)
{
  std::string result;
  std::size_t i = 0;
  while(i < location_numbers.size())
  {
    std::size_t j = i;
    while(j + 1 < location_numbers.size() &&
          location_numbers[j + 1] == location_numbers[j] + 1)
    {
      ++j;
    }
    if(!result.empty())
      result += ' ';
    result += std::to_string(location_numbers[i]);
    if(j > i)
      result += '-' + std::to_string(location_numbers[j]);
    i = j + 1;
  }
  return result.empty() ? "(empty)" : result;
}

/// Prints an interval as "[a, b]" with "-inf"/"inf" for missing ends.
static std::string print_interval(const its_intervalt &interval)
{
  return "[" + (interval.lower ? integer2string(*interval.lower) : "-inf") +
         ", " + (interval.upper ? integer2string(*interval.upper) : "inf") +
         "]";
}

void itst::output(std::ostream &out) const
{
  auto name = [this](its_vart v) { return variable_name(v); };

  out << "ITS for function " << function << '\n';
  out << "Variables:\n";
  for(its_vart v = 0; v < variable_infos.size(); ++v)
  {
    const auto &info = variable_infos[v];
    if(info.is_temporary())
      continue;
    out << "  " << info.name;
    if(info.kind == its_variable_infot::kindt::ENTRY_VALUE)
    {
      out << " (entry value of ";
      if(info.entry_value_of.has_value())
        out << variable_name(*info.entry_value_of);
      out << ")";
    }
    else
      out << " (" << info.origin << ")";
    out << " range " << print_interval(info.range) << '\n';
  }
  out << "Temporaries:\n";
  for(its_vart v = 0; v < variable_infos.size(); ++v)
  {
    const auto &info = variable_infos[v];
    if(!info.is_temporary())
      continue;
    out << "  " << info.name;
    if(info.reason.has_value())
    {
      out << ": " << to_string(info.reason->kind)
          << (info.reason->is_precision_loss() ? " (loss)" : "") << ", "
          << info.reason->description << " at "
          << short_location(info.reason->source_location);
    }
    out << '\n';
  }
  out << "Locations:\n";
  for(its_locationt l = 0; l < location_infos.size(); ++l)
  {
    const auto &info = location_infos[l];
    out << "  " << info.name << ": ";
    switch(info.kind)
    {
    case its_location_infot::kindt::ENTRY:
      out << "entry";
      break;
    case its_location_infot::kindt::EXIT:
      out << "exit";
      break;
    case its_location_infot::kindt::LOOP_HEADER:
      out << "loop header";
      break;
    case its_location_infot::kindt::AUXILIARY:
      out << "auxiliary";
      break;
    }
    if(info.goto_location_number.has_value())
      out << ", instruction " << *info.goto_location_number << " at "
          << short_location(info.source_location);
    out << '\n';
  }
  out << "Transitions:\n";
  for(its_transitiont t = 0; t < transition_infos.size(); ++t)
  {
    const auto &info = transition_infos[t];
    out << "  t" << t << ": " << location_infos[info.source].name << " -> "
        << location_infos[info.target].name << '\n';
    out << "    guard: " << info.guard.to_string(name) << '\n';
    out << "    update:";
    if(info.update.empty())
      out << " (none)";
    bool first = true;
    for(const auto &entry : info.update)
    {
      out << (first ? " " : ", ") << variable_name(entry.first)
          << " := " << entry.second.to_string(name);
      first = false;
    }
    out << '\n';
    if(info.cost != its_polynomialt::constant(1))
      out << "    cost: " << info.cost.to_string(name) << '\n';
    for(const auto &path : info.goto_paths)
      out << "    instructions: " << print_location_numbers(path) << '\n';
    for(const auto &side : info.side_conditions)
    {
      out << "    assumes " << side.constraint.to_string(name) << " ("
          << to_string(side.kind) << " in " << side.description << " at "
          << short_location(side.source_location) << ")\n";
    }
    for(const auto &assumption : info.assumptions)
    {
      out << "    assumes " << to_string(assumption.kind) << ": "
          << assumption.description << " at "
          << short_location(assumption.source_location) << '\n';
    }
    for(const auto &reason : info.dropped_conditions)
    {
      out << "    dropped condition: " << to_string(reason.kind) << ", "
          << reason.description << " at "
          << short_location(reason.source_location) << '\n';
    }
  }
  out << "Loops:\n";
  for(its_locationt h = 0; h < location_infos.size(); ++h)
  {
    if(location_infos[h].kind != its_location_infot::kindt::LOOP_HEADER)
      continue;
    const auto losses = loop_losses(h);
    const auto control_losses = loop_control_losses(h);
    out << "  " << location_infos[h].name << ": "
        << (losses.empty()           ? "exact"
            : control_losses.empty() ? "control exact"
                                     : "inexact")
        << '\n';
    const std::set<its_reasont> control(
      control_losses.begin(), control_losses.end());
    for(const auto &reason : losses)
    {
      out << (control.count(reason) != 0 ? "    control loss: " : "    loss: ")
          << to_string(reason.kind) << ", " << reason.description << " at "
          << short_location(reason.source_location) << '\n';
    }
  }
  out << "Summary:\n";
  std::ostringstream summary;
  statistics().output(summary);
  std::istringstream lines(summary.str());
  std::string line;
  while(std::getline(lines, line))
    out << "  " << line << '\n';
}
