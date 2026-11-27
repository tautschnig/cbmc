/*******************************************************************\

Module: Symbolic bound expressions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Symbolic bound expressions

#include "bound_expr.h"

#include <util/invariant.h>

#include <algorithm>
#include <ostream>
#include <sstream>

bound_factort::bound_factort(
  kindt kind,
  irep_idt name,
  std::vector<bound_exprt> operands,
  mp_integer divisor)
  : kind_(kind),
    name_(std::move(name)),
    operands_(std::move(operands)),
    divisor_(std::move(divisor))
{
}

bool bound_factort::is_non_negative() const
{
  switch(kind_)
  {
  case kindt::SYMBOL:
    return true;
  case kindt::MAX:
    return std::any_of(
      operands_.begin(),
      operands_.end(),
      [](const bound_exprt &e) { return e.is_non_negative(); });
  case kindt::MIN:
    return std::all_of(
      operands_.begin(),
      operands_.end(),
      [](const bound_exprt &e) { return e.is_non_negative(); });
  case kindt::FLOOR_DIV:
    return operands_.front().is_non_negative();
  }

  UNREACHABLE;
}

int bound_factort::compare(const bound_factort &other) const
{
  if(kind_ != other.kind_)
    return kind_ < other.kind_ ? -1 : 1;

  if(kind_ == kindt::SYMBOL)
    return id2string(name_).compare(id2string(other.name_));

  if(kind_ == kindt::FLOOR_DIV && divisor_ != other.divisor_)
    return divisor_ < other.divisor_ ? -1 : 1;

  if(operands_.size() != other.operands_.size())
    return operands_.size() < other.operands_.size() ? -1 : 1;

  for(std::size_t i = 0; i < operands_.size(); ++i)
  {
    const int r = operands_[i].compare(other.operands_[i]);
    if(r != 0)
      return r;
  }

  return 0;
}

/// Lexicographic comparison of two monomials.
static int compare_monomials(
  const bound_exprt::monomialt &a,
  const bound_exprt::monomialt &b)
{
  auto it_a = a.begin();
  auto it_b = b.begin();
  for(; it_a != a.end() && it_b != b.end(); ++it_a, ++it_b)
  {
    const int r = it_a->first.compare(it_b->first);
    if(r != 0)
      return r;
    if(it_a->second != it_b->second)
      return it_a->second < it_b->second ? -1 : 1;
  }

  if(it_a == a.end())
    return it_b == b.end() ? 0 : -1;
  return 1;
}

bound_exprt bound_exprt::constant(const mp_integer &value)
{
  bound_exprt result;
  if(value != 0)
    result.terms.emplace(monomialt{}, value);
  return result;
}

bound_exprt bound_exprt::symbol(const irep_idt &name)
{
  PRECONDITION(!name.empty());
  return from_factor(
    bound_factort{bound_factort::kindt::SYMBOL, name, {}, mp_integer{0}});
}

bound_exprt bound_exprt::infinity()
{
  bound_exprt result;
  result.infinite = true;
  return result;
}

bound_exprt bound_exprt::from_polynomial(polynomialt polynomial)
{
  bound_exprt result;
  for(auto &term : polynomial)
    add_term(result.terms, term.first, term.second);
  return result;
}

bound_exprt bound_exprt::from_factor(bound_factort factor)
{
  bound_exprt result;
  result.terms.emplace(monomialt{{std::move(factor), 1}}, mp_integer{1});
  return result;
}

bool bound_exprt::is_constant() const
{
  return !infinite &&
         (terms.empty() || (terms.size() == 1 && terms.begin()->first.empty()));
}

std::optional<mp_integer> bound_exprt::constant_value() const
{
  if(!is_constant())
    return {};
  if(terms.empty())
    return mp_integer{0};
  return terms.begin()->second;
}

bool bound_exprt::is_non_negative() const
{
  if(infinite)
    return true;

  for(const auto &term : terms)
  {
    if(term.second < 0)
      return false;
    for(const auto &factor : term.first)
    {
      if(!factor.first.is_non_negative())
        return false;
    }
  }

  return true;
}

int bound_exprt::compare(const bound_exprt &other) const
{
  if(infinite != other.infinite)
    return infinite ? 1 : -1;

  auto it_a = terms.begin();
  auto it_b = other.terms.begin();
  for(; it_a != terms.end() && it_b != other.terms.end(); ++it_a, ++it_b)
  {
    const int r = compare_monomials(it_a->first, it_b->first);
    if(r != 0)
      return r;
    if(it_a->second != it_b->second)
      return it_a->second < it_b->second ? -1 : 1;
  }

  if(it_a == terms.end())
    return it_b == other.terms.end() ? 0 : -1;
  return 1;
}

void bound_exprt::add_term(
  polynomialt &dest,
  const monomialt &monomial,
  const mp_integer &c)
{
  if(c == 0)
    return;

  auto entry = dest.emplace(monomial, mp_integer{0}).first;
  entry->second += c;
  if(entry->second == 0)
    dest.erase(entry);
}

bound_exprt::monomialt
bound_exprt::multiply(const monomialt &a, const monomialt &b)
{
  monomialt result = a;
  for(const auto &factor : b)
    result[factor.first] += factor.second;

  // min(1, f) * f = f for a non-negative factor f (our simplification rule,
  // used without a name in [T] Table 3.5): min(1, f) is 0 if f is 0 and 1
  // otherwise, as f takes integer values.
  for(auto it = result.begin(); it != result.end();)
  {
    const bound_factort &factor = it->first;
    bool drop = false;
    if(
      factor.kind() == bound_factort::kindt::MIN &&
      factor.operands().size() == 2 &&
      factor.operands()[0].constant_value() == mp_integer{1})
    {
      const polynomialt &other = factor.operands()[1].polynomial();
      if(
        other.size() == 1 && other.begin()->second == 1 &&
        other.begin()->first.size() == 1 &&
        other.begin()->first.begin()->second == 1)
      {
        const bound_factort &f = other.begin()->first.begin()->first;
        drop = f.is_non_negative() && result.find(f) != result.end();
      }
    }

    if(drop)
      it = result.erase(it);
    else
      ++it;
  }

  return result;
}

bound_exprt &bound_exprt::operator+=(const bound_exprt &other)
{
  if(infinite || other.infinite)
  {
    *this = infinity();
    return *this;
  }

  for(const auto &term : other.terms)
    add_term(terms, term.first, term.second);

  return *this;
}

bound_exprt &bound_exprt::operator-=(const bound_exprt &other)
{
  PRECONDITION(!other.infinite);
  if(infinite)
    return *this;

  for(const auto &term : other.terms)
    add_term(terms, term.first, -term.second);

  return *this;
}

bound_exprt &bound_exprt::operator*=(const bound_exprt &other)
{
  if(is_zero() || other.is_zero())
  {
    *this = bound_exprt{};
    return *this;
  }

  if(infinite || other.infinite)
  {
    *this = infinity();
    return *this;
  }

  polynomialt result;
  for(const auto &t1 : terms)
    for(const auto &t2 : other.terms)
      add_term(result, multiply(t1.first, t2.first), t1.second * t2.second);

  terms = std::move(result);
  return *this;
}

bound_exprt operator+(bound_exprt a, const bound_exprt &b)
{
  a += b;
  return a;
}

bound_exprt operator-(bound_exprt a, const bound_exprt &b)
{
  a -= b;
  return a;
}

bound_exprt operator*(bound_exprt a, const bound_exprt &b)
{
  a *= b;
  return a;
}

bound_exprt operator+(bound_exprt a, const mp_integer &b)
{
  a += bound_exprt::constant(b);
  return a;
}

bound_exprt operator-(bound_exprt a, const mp_integer &b)
{
  a -= bound_exprt::constant(b);
  return a;
}

bound_exprt operator*(const mp_integer &a, bound_exprt b)
{
  b *= bound_exprt::constant(a);
  return b;
}

/// The single factor of \p e if \p e is a factor of the given kind with
/// coefficient and exponent 1, else nullptr.
static const bound_factort *
as_factor(const bound_exprt &e, bound_factort::kindt kind)
{
  if(e.is_infinity() || e.polynomial().size() != 1)
    return nullptr;
  const auto &term = *e.polynomial().begin();
  if(term.second != 1 || term.first.size() != 1)
    return nullptr;
  const auto &factor = *term.first.begin();
  if(factor.second != 1 || factor.first.kind() != kind)
    return nullptr;
  return &factor.first;
}

/// Flattens nested operators of kind \p kind and removes duplicates.
static std::vector<bound_exprt>
flatten(std::vector<bound_exprt> operands, bound_factort::kindt kind)
{
  std::vector<bound_exprt> result;
  while(!operands.empty())
  {
    bound_exprt e = std::move(operands.back());
    operands.pop_back();
    if(const bound_factort *f = as_factor(e, kind))
      operands.insert(
        operands.end(), f->operands().begin(), f->operands().end());
    else
      result.push_back(std::move(e));
  }

  std::sort(result.begin(), result.end());
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return result;
}

/// Whether monomial \p small is at most monomial \p large for all values of
/// the factors: \p large is \p small times factors that all occur in
/// \p small, and all these factors are non-negative integers (if one of
/// them is 0, \p small is 0; otherwise each is at least 1).
static bool monomial_le(
  const bound_exprt::monomialt &small,
  const bound_exprt::monomialt &large)
{
  for(const auto &factor : large)
  {
    if(!factor.first.is_non_negative())
      return false;
    const auto it = small.find(factor.first);
    if(it == small.end() || it->second > factor.second)
      return false;
  }
  for(const auto &factor : small)
  {
    if(large.find(factor.first) == large.end())
      return false;
  }
  return true;
}

/// Whether \p a <= \p b holds for all values of the symbols, by syntactic
/// rules: the difference is non-negative; max(a1, ..., ak) <= b if all
/// ai <= b; a <= min(b1, ..., bk) if a <= all bi; a <= max(b1, ..., bk) if
/// a <= some bi; min(a1, ..., ak) <= b if some ai <= b; and monomial-wise
/// domination of polynomials with non-negative coefficients (monomial_le).
static bool known_le(const bound_exprt &a, const bound_exprt &b)
{
  if(b.is_infinity())
    return true;
  if(a.is_infinity())
    return false;
  if((b - a).is_non_negative())
    return true;
  if(const bound_factort *f = as_factor(a, bound_factort::kindt::MAX))
  {
    return std::all_of(
      f->operands().begin(),
      f->operands().end(),
      [&b](const bound_exprt &op) { return known_le(op, b); });
  }
  if(const bound_factort *f = as_factor(b, bound_factort::kindt::MIN))
  {
    return std::all_of(
      f->operands().begin(),
      f->operands().end(),
      [&a](const bound_exprt &op) { return known_le(a, op); });
  }
  if(const bound_factort *f = as_factor(b, bound_factort::kindt::MAX))
  {
    if(std::any_of(
         f->operands().begin(),
         f->operands().end(),
         [&a](const bound_exprt &op) { return known_le(a, op); }))
    {
      return true;
    }
  }
  if(const bound_factort *f = as_factor(a, bound_factort::kindt::MIN))
  {
    if(std::any_of(
         f->operands().begin(),
         f->operands().end(),
         [&b](const bound_exprt &op) { return known_le(op, b); }))
    {
      return true;
    }
  }
  // floor(e / k) <= b if e <= k * b + (k - 1)
  if(const bound_factort *f = as_factor(a, bound_factort::kindt::FLOOR_DIV))
  {
    if(known_le(f->operands().front(), f->divisor() * b + (f->divisor() - 1)))
    {
      return true;
    }
  }

  // max(b1, ..., bk) + r, with r free of that max: a <= bi + r for some i;
  // max(a1, ..., ak) + r <= b if ai + r <= b for all i
  const auto split_max = [](const bound_exprt &e)
    -> std::optional<std::pair<const bound_factort *, bound_exprt>>
  {
    std::optional<std::pair<const bound_factort *, bound_exprt>> result;
    for(const auto &term : e.polynomial())
    {
      if(
        term.second == 1 && term.first.size() == 1 &&
        term.first.begin()->second == 1 &&
        term.first.begin()->first.kind() == bound_factort::kindt::MAX)
      {
        if(result.has_value())
          return {};
        bound_exprt rest = e;
        rest -= bound_exprt::from_polynomial({{term.first, mp_integer{1}}});
        result = std::make_pair(&term.first.begin()->first, rest);
      }
    }
    if(result.has_value() && result->second.is_zero())
      return {};
    return result;
  };
  if(const auto split = split_max(b))
  {
    if(std::any_of(
         split->first->operands().begin(),
         split->first->operands().end(),
         [&](const bound_exprt &op)
         { return known_le(a, op + split->second); }))
    {
      return true;
    }
  }
  if(const auto split = split_max(a))
  {
    if(std::all_of(
         split->first->operands().begin(),
         split->first->operands().end(),
         [&](const bound_exprt &op)
         { return known_le(op + split->second, b); }))
    {
      return true;
    }
  }

  // monomial-wise: every term of a is covered by a term of b
  if(!a.is_non_negative() || !b.is_non_negative())
    return false;
  bound_exprt::polynomialt budget = b.polynomial();
  for(const auto &term : a.polynomial())
  {
    mp_integer needed = term.second;
    for(auto &candidate : budget)
    {
      if(needed == 0)
        break;
      if(candidate.second == 0 || !monomial_le(term.first, candidate.first))
        continue;
      const mp_integer used = std::min(needed, candidate.second);
      candidate.second -= used;
      needed -= used;
    }
    if(needed > 0)
      return false;
  }
  return true;
}

/// Removes each operand \p a for which another operand \p b exists such that
/// \p a is syntactically dominated, i.e., `a <= b` (for \p keep_larger) or
/// `b <= a` (otherwise) by known_le.
static void
remove_dominated(std::vector<bound_exprt> &operands, bool keep_larger)
{
  std::vector<bool> removed(operands.size(), false);
  for(std::size_t i = 0; i < operands.size(); ++i)
  {
    for(std::size_t j = 0; j < operands.size() && !removed[i]; ++j)
    {
      if(i == j || removed[j])
        continue;
      if(
        keep_larger ? known_le(operands[i], operands[j])
                    : known_le(operands[j], operands[i]))
      {
        removed[i] = true;
      }
    }
  }

  std::vector<bound_exprt> result;
  for(std::size_t i = 0; i < operands.size(); ++i)
  {
    if(!removed[i])
      result.push_back(std::move(operands[i]));
  }
  operands = std::move(result);
}

/// The part with positive coefficients common to all operands: for each
/// monomial the minimum of its coefficients across all operands (0 where
/// absent), if that is positive.
static bound_exprt
common_positive_part(const std::vector<bound_exprt> &operands)
{
  bound_exprt::polynomialt result;
  for(const auto &term : operands.front().polynomial())
  {
    mp_integer coefficient = term.second;
    for(const auto &e : operands)
    {
      const auto it = e.polynomial().find(term.first);
      coefficient = it == e.polynomial().end()
                      ? mp_integer{0}
                      : std::min(coefficient, it->second);
    }
    if(coefficient > 0)
      result.emplace(term.first, coefficient);
  }
  return bound_exprt::from_polynomial(std::move(result));
}

bound_exprt max(std::vector<bound_exprt> operands)
{
  PRECONDITION(!operands.empty());
  for(const auto &e : operands)
  {
    if(e.is_infinity())
      return bound_exprt::infinity();
  }

  operands = flatten(std::move(operands), bound_factort::kindt::MAX);
  remove_dominated(operands, true);
  if(operands.size() == 1)
    return operands.front();

  const bound_exprt common = common_positive_part(operands);
  if(!common.is_zero())
  {
    for(auto &e : operands)
      e -= common;
    return common + max(std::move(operands));
  }

  return bound_exprt::from_factor(bound_factort{
    bound_factort::kindt::MAX, irep_idt{}, std::move(operands), mp_integer{0}});
}

bound_exprt max(const bound_exprt &a, const bound_exprt &b)
{
  return max(std::vector<bound_exprt>{a, b});
}

bound_exprt min(std::vector<bound_exprt> operands)
{
  PRECONDITION(!operands.empty());
  operands.erase(
    std::remove_if(
      operands.begin(),
      operands.end(),
      [](const bound_exprt &e) { return e.is_infinity(); }),
    operands.end());
  if(operands.empty())
    return bound_exprt::infinity();

  operands = flatten(std::move(operands), bound_factort::kindt::MIN);
  remove_dominated(operands, false);
  if(operands.size() == 1)
    return operands.front();

  const bound_exprt common = common_positive_part(operands);
  if(!common.is_zero())
  {
    for(auto &e : operands)
      e -= common;
    return common + min(std::move(operands));
  }

  return bound_exprt::from_factor(bound_factort{
    bound_factort::kindt::MIN, irep_idt{}, std::move(operands), mp_integer{0}});
}

bound_exprt min(const bound_exprt &a, const bound_exprt &b)
{
  return min(std::vector<bound_exprt>{a, b});
}

/// floor(a / b) for b > 0.
static mp_integer floor_divide(const mp_integer &a, const mp_integer &b)
{
  mp_integer q = a / b;
  if(q * b > a)
    q -= 1;
  return q;
}

bound_exprt floor_div(const bound_exprt &dividend, const mp_integer &divisor)
{
  PRECONDITION(divisor > 0);
  if(dividend.is_infinity() || divisor == 1)
    return dividend;

  // floor((d * g + r) / d) = g + floor(r / d) for integer-valued g.
  bound_exprt::polynomialt quotient, remainder;
  for(const auto &term : dividend.polynomial())
  {
    const mp_integer q = floor_divide(term.second, divisor);
    const mp_integer r = term.second - q * divisor;
    if(q != 0)
      quotient.emplace(term.first, q);
    if(r != 0)
      remainder.emplace(term.first, r);
  }

  bound_exprt result;
  result.terms = std::move(quotient);
  if(remainder.empty())
    return result;

  bound_exprt rest;
  rest.terms = std::move(remainder);
  if(rest.is_constant())
    return result; // 0 <= r < d, hence floor(r / d) = 0

  return result + bound_exprt::from_factor(bound_factort{
                    bound_factort::kindt::FLOOR_DIV,
                    irep_idt{},
                    {std::move(rest)},
                    divisor});
}

/// Evaluates a factor.
/// \return the value, or an empty optional if it is infinite
static std::optional<mp_integer> evaluate_factor(
  const bound_factort &factor,
  const std::map<irep_idt, mp_integer> &valuation)
{
  switch(factor.kind())
  {
  case bound_factort::kindt::SYMBOL:
  {
    const auto it = valuation.find(factor.name());
    PRECONDITION(it != valuation.end());
    return it->second;
  }
  case bound_factort::kindt::MAX:
  case bound_factort::kindt::MIN:
  {
    std::optional<mp_integer> result;
    for(const auto &op : factor.operands())
    {
      const auto value = op.evaluate(valuation);
      INVARIANT(value.has_value(), "operands of max/min are finite");
      if(
        !result.has_value() ||
        (factor.kind() == bound_factort::kindt::MAX ? *value > *result
                                                    : *value < *result))
      {
        result = value;
      }
    }
    return result;
  }
  case bound_factort::kindt::FLOOR_DIV:
  {
    const auto value = factor.operands().front().evaluate(valuation);
    INVARIANT(value.has_value(), "dividend is finite");
    return floor_divide(*value, factor.divisor());
  }
  }

  UNREACHABLE;
}

std::optional<mp_integer>
bound_exprt::evaluate(const std::map<irep_idt, mp_integer> &valuation) const
{
  if(infinite)
    return {};

  mp_integer result = 0;
  for(const auto &term : terms)
  {
    mp_integer product = term.second;
    for(const auto &factor : term.first)
    {
      const auto value = evaluate_factor(factor.first, valuation);
      INVARIANT(value.has_value(), "factors are finite");
      for(std::size_t k = 0; k < factor.second; ++k)
        product *= *value;
    }
    result += product;
  }

  return result;
}

static void output_factor(std::ostream &out, const bound_factort &factor)
{
  switch(factor.kind())
  {
  case bound_factort::kindt::SYMBOL:
    out << factor.name();
    return;
  case bound_factort::kindt::MAX:
  case bound_factort::kindt::MIN:
  {
    out << (factor.kind() == bound_factort::kindt::MAX ? "max(" : "min(");
    // Constants are printed last, as in max(n - 1, 0) of [T] Table 3.2.
    std::vector<const bound_exprt *> ordered;
    for(const auto &op : factor.operands())
      ordered.push_back(&op);
    std::stable_partition(
      ordered.begin(),
      ordered.end(),
      [](const bound_exprt *op) { return !op->is_constant(); });
    bool first = true;
    for(const bound_exprt *op_ptr : ordered)
    {
      const bound_exprt &op = *op_ptr;
      if(!first)
        out << ", ";
      first = false;
      out << op;
    }
    out << ')';
    return;
  }
  case bound_factort::kindt::FLOOR_DIV:
  {
    const bound_exprt &dividend = factor.operands().front();
    out << "floor(";
    if(dividend.polynomial().size() > 1)
      out << '(' << dividend << ')';
    else
      out << dividend;
    out << " / " << factor.divisor() << ')';
    return;
  }
  }

  UNREACHABLE;
}

/// Total exponent of a monomial, used to order terms for output.
static std::size_t total_exponent(const bound_exprt::monomialt &monomial)
{
  std::size_t result = 0;
  for(const auto &factor : monomial)
    result += factor.second;
  return result;
}

std::string bound_exprt::to_string() const
{
  if(infinite)
    return "inf";
  if(terms.empty())
    return "0";

  // Terms of higher total exponent first, the constant term last.
  std::vector<const polynomialt::value_type *> ordered;
  for(const auto &term : terms)
    ordered.push_back(&term);
  std::stable_sort(
    ordered.begin(),
    ordered.end(),
    [](const polynomialt::value_type *a, const polynomialt::value_type *b)
    { return total_exponent(a->first) > total_exponent(b->first); });

  std::ostringstream out;
  bool first = true;
  for(const auto *term : ordered)
  {
    const mp_integer &c = term->second;
    if(first)
      out << (c < 0 ? "-" : "");
    else
      out << (c < 0 ? " - " : " + ");
    first = false;

    const mp_integer abs_c = c < 0 ? -c : c;
    if(term->first.empty())
    {
      out << abs_c;
      continue;
    }
    if(abs_c != 1)
      out << abs_c << " * ";

    bool first_factor = true;
    for(const auto &factor : term->first)
    {
      if(!first_factor)
        out << " * ";
      first_factor = false;
      output_factor(out, factor.first);
      if(factor.second > 1)
        out << '^' << factor.second;
    }
  }

  return out.str();
}

std::ostream &operator<<(std::ostream &out, const bound_exprt &expr)
{
  return out << expr.to_string();
}

/// Degree of a factor; see asymptotic_degree.
static std::size_t factor_degree(const bound_factort &factor)
{
  switch(factor.kind())
  {
  case bound_factort::kindt::SYMBOL:
    return 1;
  case bound_factort::kindt::MAX:
  case bound_factort::kindt::MIN:
  {
    std::optional<std::size_t> result;
    for(const auto &op : factor.operands())
    {
      const std::size_t d = *asymptotic_degree(op);
      if(
        !result.has_value() ||
        (factor.kind() == bound_factort::kindt::MAX ? d > *result
                                                    : d < *result))
      {
        result = d;
      }
    }
    return *result;
  }
  case bound_factort::kindt::FLOOR_DIV:
    return *asymptotic_degree(factor.operands().front());
  }

  UNREACHABLE;
}

std::optional<std::size_t> asymptotic_degree(const bound_exprt &expr)
{
  if(expr.is_infinity())
    return {};

  std::size_t result = 0;
  for(const auto &term : expr.polynomial())
  {
    std::size_t degree = 0;
    for(const auto &factor : term.first)
      degree += factor.second * factor_degree(factor.first);
    result = std::max(result, degree);
  }

  return result;
}

int compare_asymptotic_degree(const bound_exprt &a, const bound_exprt &b)
{
  const auto da = asymptotic_degree(a);
  const auto db = asymptotic_degree(b);
  if(!da.has_value() || !db.has_value())
    return da.has_value() ? -1 : (db.has_value() ? 1 : 0);
  if(*da == *db)
    return 0;
  return *da < *db ? -1 : 1;
}

std::string complexity_class(const bound_exprt &expr)
{
  const auto degree = asymptotic_degree(expr);
  if(!degree.has_value())
    return "unbounded";
  if(*degree == 0)
    return "O(1)";
  if(*degree == 1)
    return "O(n)";
  return "O(n^" + std::to_string(*degree) + ")";
}
