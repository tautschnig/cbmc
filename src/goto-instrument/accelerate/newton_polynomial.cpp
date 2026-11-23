/*******************************************************************\

Module: Loop Acceleration

Author: Kiro

\*******************************************************************/

/// \file
/// Exact polynomials in the iteration count, in the binomial basis

#include "newton_polynomial.h"

#include <util/invariant.h>

#include <algorithm>

/// Product of two polynomials over the atoms.
static newton_polynomialt::coefficientt multiply(
  const newton_polynomialt::coefficientt &a,
  const newton_polynomialt::coefficientt &b)
{
  newton_polynomialt::coefficientt result;
  for(const auto &ma : a)
  {
    for(const auto &mb : b)
    {
      newton_polynomialt::monomialt m = ma.first;
      for(const auto &factor : mb.first)
        m[factor.first] += factor.second;
      mp_integer &c = result[m];
      c += ma.second * mb.second;
      if(c == 0)
        result.erase(m);
    }
  }
  return result;
}

newton_polynomialt newton_polynomialt::constant(const mp_integer &value)
{
  newton_polynomialt result;
  result.add_term(0, monomialt{}, value);
  return result;
}

newton_polynomialt newton_polynomialt::atom(std::size_t index)
{
  newton_polynomialt result;
  result.add_term(0, monomialt{{index, 1}}, 1);
  return result;
}

newton_polynomialt newton_polynomialt::binomial(std::size_t k)
{
  newton_polynomialt result;
  result.add_term(k, monomialt{}, 1);
  return result;
}

void newton_polynomialt::add_term(
  std::size_t k,
  const monomialt &monomial,
  const mp_integer &c)
{
  if(c == 0)
    return;

  coefficientt &coefficient = terms[k];
  mp_integer &entry = coefficient[monomial];
  entry += c;
  if(entry == 0)
  {
    coefficient.erase(monomial);
    if(coefficient.empty())
      terms.erase(k);
  }
}

std::size_t newton_polynomialt::degree() const
{
  return terms.empty() ? 0 : terms.rbegin()->first;
}

const newton_polynomialt::coefficientt &
newton_polynomialt::coefficient(std::size_t k) const
{
  static const coefficientt zero;
  const auto it = terms.find(k);
  return it == terms.end() ? zero : it->second;
}

bool newton_polynomialt::contains_atom(std::size_t index) const
{
  for(const auto &term : terms)
    for(const auto &monomial : term.second)
      if(monomial.first.find(index) != monomial.first.end())
        return true;
  return false;
}

std::vector<std::size_t> newton_polynomialt::atoms() const
{
  std::vector<std::size_t> result;
  for(const auto &term : terms)
    for(const auto &monomial : term.second)
      for(const auto &factor : monomial.first)
        result.push_back(factor.first);
  std::sort(result.begin(), result.end());
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return result;
}

newton_polynomialt &newton_polynomialt::operator+=(const newton_polynomialt &o)
{
  for(const auto &term : o.terms)
    for(const auto &monomial : term.second)
      add_term(term.first, monomial.first, monomial.second);
  return *this;
}

newton_polynomialt &newton_polynomialt::operator-=(const newton_polynomialt &o)
{
  for(const auto &term : o.terms)
    for(const auto &monomial : term.second)
      add_term(term.first, monomial.first, -monomial.second);
  return *this;
}

newton_polynomialt newton_polynomialt::operator-() const
{
  newton_polynomialt result;
  result -= *this;
  return result;
}

newton_polynomialt
newton_polynomialt::operator*(const newton_polynomialt &other) const
{
  // C(n, a) * C(n, b) = sum_{j = 0}^{min(a, b)}
  //   (a + b - j)! / (j! (a - j)! (b - j)!) * C(n, a + b - j)
  newton_polynomialt result;
  for(const auto &ta : terms)
  {
    for(const auto &tb : other.terms)
    {
      const std::size_t a = ta.first;
      const std::size_t b = tb.first;
      const coefficientt product = multiply(ta.second, tb.second);
      for(std::size_t j = 0; j <= std::min(a, b); ++j)
      {
        const mp_integer m =
          factorial(a + b - j) /
          (factorial(j) * factorial(a - j) * factorial(b - j));
        for(const auto &monomial : product)
          result.add_term(a + b - j, monomial.first, m * monomial.second);
      }
    }
  }
  return result;
}

newton_polynomialt newton_polynomialt::summation() const
{
  // sum_{t = 0}^{n - 1} C(t, k) = C(n, k + 1)
  newton_polynomialt result;
  for(const auto &term : terms)
    result.terms[term.first + 1] = term.second;
  return result;
}

newton_polynomialt newton_polynomialt::shift() const
{
  // C(n + 1, k) = C(n, k) + C(n, k - 1)
  newton_polynomialt result = *this;
  result += difference();
  return result;
}

newton_polynomialt newton_polynomialt::difference() const
{
  newton_polynomialt result;
  for(const auto &term : terms)
  {
    if(term.first > 0)
      result.terms[term.first - 1] = term.second;
  }
  return result;
}

newton_polynomialt newton_polynomialt::substitute(
  const std::map<std::size_t, newton_polynomialt> &replacement) const
{
  newton_polynomialt result;
  for(const auto &term : terms)
  {
    for(const auto &monomial : term.second)
    {
      newton_polynomialt product;
      monomialt kept;
      for(const auto &factor : monomial.first)
      {
        if(replacement.find(factor.first) == replacement.end())
          kept.insert(factor);
      }
      product.add_term(term.first, kept, monomial.second);
      for(const auto &factor : monomial.first)
      {
        const auto it = replacement.find(factor.first);
        if(it == replacement.end())
          continue;
        for(std::size_t e = 0; e < factor.second; ++e)
          product = product * it->second;
      }
      result += product;
    }
  }
  return result;
}

/// \return C(\p n, \p k) for an arbitrary integer \p n >= 0
static mp_integer binomial_of(const mp_integer &n, std::size_t k)
{
  mp_integer falling = 1;
  for(std::size_t i = 0; i < k; ++i)
    falling *= n - i;
  return falling / newton_polynomialt::factorial(k);
}

mp_integer newton_polynomialt::evaluate(
  const mp_integer &n,
  const std::vector<mp_integer> &atom_values) const
{
  PRECONDITION(n >= 0);
  mp_integer result = 0;
  for(const auto &term : terms)
  {
    mp_integer coefficient_value = 0;
    for(const auto &monomial : term.second)
    {
      mp_integer value = monomial.second;
      for(const auto &factor : monomial.first)
      {
        PRECONDITION(factor.first < atom_values.size());
        for(std::size_t e = 0; e < factor.second; ++e)
          value *= atom_values[factor.first];
      }
      coefficient_value += value;
    }
    result += coefficient_value * binomial_of(n, term.first);
  }
  return result;
}

std::map<std::size_t, std::map<newton_polynomialt::monomialt, rationalt>>
newton_polynomialt::power_basis() const
{
  std::map<std::size_t, std::map<monomialt, rationalt>> result;
  for(const auto &term : terms)
  {
    // Coefficients of the falling factorial n (n - 1) ... (n - k + 1).
    const std::size_t k = term.first;
    std::vector<mp_integer> falling{1};
    for(std::size_t i = 0; i < k; ++i)
    {
      std::vector<mp_integer> next(falling.size() + 1, 0);
      for(std::size_t m = 0; m < falling.size(); ++m)
      {
        next[m + 1] += falling[m];
        next[m] -= falling[m] * i;
      }
      falling.swap(next);
    }
    const rationalt k_factorial{factorial(k)};
    for(std::size_t m = 0; m < falling.size(); ++m)
    {
      if(falling[m] == 0)
        continue;
      for(const auto &monomial : term.second)
      {
        rationalt c{falling[m] * monomial.second};
        c /= k_factorial;
        rationalt &entry = result[m][monomial.first];
        entry += c;
        if(entry == rationalt{0})
          result[m].erase(monomial.first);
      }
      if(result[m].empty())
        result.erase(m);
    }
  }
  return result;
}

/// \return 1 if \p c is provably >= 0, -1 if provably <= 0 and 2 if it is
///   zero; 0 if none of these could be shown
static int sign_of(
  const newton_polynomialt::coefficientt &c,
  const std::function<bool(std::size_t)> &atom_is_non_negative)
{
  if(c.empty())
    return 2;

  int sign = 0;
  for(const auto &monomial : c)
  {
    for(const auto &factor : monomial.first)
    {
      if(factor.second % 2 != 0 && !atom_is_non_negative(factor.first))
        return 0;
    }
    const int this_sign = monomial.second > 0 ? 1 : -1;
    if(sign != 0 && sign != this_sign)
      return 0;
    sign = this_sign;
  }
  return sign;
}

bool newton_polynomialt::is_monotone(
  const std::function<bool(std::size_t)> &atom_is_non_negative) const
{
  // A polynomial of degree at most 1 in n is affine in n, for any values of
  // the atoms.
  if(degree() <= 1)
    return true;

  // p(n + 1) - p(n) = sum_k c_k C(n, k) with C(n, k) >= 0 for n >= 0.
  int overall = 2;
  for(const auto &term : difference().terms)
  {
    const int sign = sign_of(term.second, atom_is_non_negative);
    if(sign == 0)
      return false;
    if(sign == 2)
      continue;
    if(overall != 2 && overall != sign)
      return false;
    overall = sign;
  }
  return true;
}

mp_integer
newton_polynomialt::binomial_coefficient(std::size_t n, std::size_t k)
{
  if(k > n)
    return 0;
  return binomial_of(n, k);
}

mp_integer newton_polynomialt::factorial(std::size_t n)
{
  mp_integer result = 1;
  for(std::size_t i = 2; i <= n; ++i)
    result *= i;
  return result;
}
