/*******************************************************************\

Module: Loop Acceleration

Author: Kiro

\*******************************************************************/

/// \file
/// Exact polynomials in the iteration count n, in the binomial (Newton)
/// basis C(n, 0), C(n, 1), C(n, 2), ..., with coefficients that are
/// polynomials with integer coefficients over a set of atoms (loop-invariant
/// values and the values of variables before the loop).
///
/// The binomial basis is closed under the operations needed to solve
/// triangular polynomial recurrences: multiplication (the product
/// C(n, a) * C(n, b) is a non-negative integer combination of binomials),
/// summation (sum_{t < n} C(t, k) = C(n, k + 1)) and shifting
/// (C(n + 1, k) = C(n, k) + C(n, k - 1)). Starting from integer
/// coefficients, all closed forms therefore have integer coefficients in
/// this basis, even where their coefficients in the power basis n^k are
/// proper fractions (e.g. n * (n - 1) / 2).

#ifndef CPROVER_GOTO_INSTRUMENT_ACCELERATE_NEWTON_POLYNOMIAL_H
#define CPROVER_GOTO_INSTRUMENT_ACCELERATE_NEWTON_POLYNOMIAL_H

#include <util/mp_arith.h>
#include <util/rational.h>

#include <functional>
#include <map>
#include <vector>

class newton_polynomialt
{
public:
  /// A power product of atoms: atom index -> exponent (exponents >= 1).
  using monomialt = std::map<std::size_t, std::size_t>;
  /// A polynomial over the atoms with integer coefficients.
  using coefficientt = std::map<monomialt, mp_integer>;

  /// The zero polynomial.
  newton_polynomialt() = default;

  /// \param value: the constant
  /// \return the constant polynomial \p value
  static newton_polynomialt constant(const mp_integer &value);

  /// \param index: index of an atom
  /// \return the polynomial consisting of the atom with index \p index
  static newton_polynomialt atom(std::size_t index);

  /// \param k: the index of the binomial
  /// \return the binomial C(n, \p k)
  static newton_polynomialt binomial(std::size_t k);

  bool is_zero() const
  {
    return terms.empty();
  }

  /// \return the largest k such that C(n, k) has a non-zero coefficient (0
  ///   for the zero polynomial); this is the degree in n.
  std::size_t degree() const;

  /// \param k: the index of the binomial
  /// \return the coefficient of C(n, \p k)
  const coefficientt &coefficient(std::size_t k) const;

  /// \param index: index of an atom
  /// \return true iff the atom with index \p index occurs
  bool contains_atom(std::size_t index) const;

  /// \return the indices of the atoms that occur
  std::vector<std::size_t> atoms() const;

  newton_polynomialt &operator+=(const newton_polynomialt &other);
  newton_polynomialt &operator-=(const newton_polynomialt &other);
  newton_polynomialt operator*(const newton_polynomialt &other) const;
  newton_polynomialt operator-() const;
  bool operator==(const newton_polynomialt &other) const
  {
    return terms == other.terms;
  }

  /// \return the polynomial q with q(n) = sum_{t = 0}^{n - 1} p(t), where p
  ///   is this polynomial
  newton_polynomialt summation() const;

  /// \return the polynomial q with q(n) = p(n + 1)
  newton_polynomialt shift() const;

  /// \return the forward difference p(n + 1) - p(n)
  newton_polynomialt difference() const;

  /// Replace atoms by polynomials (which may depend on n).
  /// \param replacement: polynomials to substitute, by atom index; atoms
  ///   without an entry are kept
  /// \return the polynomial after the substitution
  newton_polynomialt substitute(
    const std::map<std::size_t, newton_polynomialt> &replacement) const;

  /// \param n: the value of the iteration count
  /// \param atom_values: values of the atoms, indexed by atom index
  /// \return the value of the polynomial
  mp_integer evaluate(
    const mp_integer &n,
    const std::vector<mp_integer> &atom_values) const;

  /// Convert to the power basis.
  /// \return map from m to the coefficient of n^m, with rational
  ///   coefficients
  std::map<std::size_t, std::map<monomialt, rationalt>> power_basis() const;

  /// Decide whether the polynomial is monotone (non-decreasing or
  /// non-increasing) in n for n >= 0, for every value of the atoms. The
  /// check is sufficient, not necessary: polynomials of degree at most 1
  /// are monotone; otherwise every coefficient of the forward difference must
  /// be provably non-negative, or every one provably non-positive.
  /// \param atom_is_non_negative: tells whether an atom is known to be >= 0
  /// \return true if the polynomial is monotone
  bool is_monotone(
    const std::function<bool(std::size_t)> &atom_is_non_negative) const;

  /// \return the binomial coefficient C(\p n, \p k), for \p n >= 0
  static mp_integer binomial_coefficient(std::size_t n, std::size_t k);

  /// \return \p n factorial
  static mp_integer factorial(std::size_t n);

  /// terms[k] is the coefficient of C(n, k); no entry has a zero
  /// coefficient, and no coefficient has a zero entry.
  std::map<std::size_t, coefficientt> terms;

protected:
  void add_term(std::size_t k, const monomialt &monomial, const mp_integer &c);
};

#endif // CPROVER_GOTO_INSTRUMENT_ACCELERATE_NEWTON_POLYNOMIAL_H
