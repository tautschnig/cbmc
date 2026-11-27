/*******************************************************************\

Module: Symbolic bound expressions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Symbolic bound expressions used by the difference-constraint bound
/// analysis (Sinn, "Automated Complexity Analysis for Imperative Programs",
/// PhD thesis, TU Wien, 2016, Def. 17 on p. 40; referred to as [T] below).
///
/// A bound expression is built from integer constants, symbols (the
/// symbolic constants of a difference constraint program, each of which
/// denotes a natural number), +, *, max, min, floor division by a positive
/// constant, and infinity. Expressions are kept in a normal form: a
/// polynomial with integer coefficients whose monomials are products of
/// factors, where a factor is a symbol or a max, min or floor-division node
/// over normalised operands. Two expressions that are equal modulo the
/// normalisation rules compare equal.
///
/// Design choices not specified in [T] (which only says that bound
/// expressions "can be reduced to human readable size by applying basic
/// rules of arithmetic", p. 46):
/// - Products are expanded into sums of monomials.
/// - max and min are flattened, deduplicated, and an operand is dropped if
///   it is syntactically dominated by another operand: the difference is a
///   polynomial with non-negative coefficients over non-negative factors;
///   or the rules a <= max(.., a, ..), min(.., a, ..) <= a, max(a1, a2)
///   <= b if a1 <= b and a2 <= b, and a <= min(b1, b2) if a <= b1 and
///   a <= b2 apply (also with a common summand: a <= max(b1, b2) + r if
///   a <= b1 + r); or floor(e / k) <= b because e <= k * b + k - 1; or
///   every term c * m of one operand is covered by terms c' * m' of the
///   other with m' = m times factors of m (so n <= n^2 for a natural number
///   n).
///   A common part with positive coefficients is moved out:
///   max(a + g, b + g) = g + max(a, b).
/// - min(1, f) * f = f for a non-negative factor f (used in [T] Table 3.5).
/// - Plain division "/" of [T] Def. 17 is not supported, only floor
///   division by a positive constant (as in JAR'17 Def. 15).
/// - inf + e = inf, max(e, inf) = inf, min(e, inf) = e, and 0 * inf = 0.
///   Multiplication of inf with any other expression yields inf, which is
///   an upper bound as long as that expression is non-negative.

#ifndef CPROVER_BOUND_ANALYSIS_BOUND_EXPR_H
#define CPROVER_BOUND_ANALYSIS_BOUND_EXPR_H

#include <util/irep.h>
#include <util/mp_arith.h>

#include <iosfwd>
#include <map>
#include <optional>
#include <string>
#include <vector>

class bound_exprt;

/// A factor of a monomial of a bound expression: a symbol, or a max, min or
/// floor-division node over normalised bound expressions.
class bound_factort
{
public:
  enum class kindt
  {
    SYMBOL,
    MAX,
    MIN,
    FLOOR_DIV
  };

  kindt kind() const
  {
    return kind_;
  }

  /// The name of a SYMBOL factor.
  const irep_idt &name() const
  {
    return name_;
  }

  /// The operands of a MAX or MIN factor (at least two, sorted, no
  /// duplicates), or the single dividend of a FLOOR_DIV factor.
  const std::vector<bound_exprt> &operands() const
  {
    return operands_;
  }

  /// The divisor (at least 2) of a FLOOR_DIV factor.
  const mp_integer &divisor() const
  {
    return divisor_;
  }

  /// True if the factor is known to denote a non-negative value: symbols
  /// denote natural numbers, a max is non-negative if one of its operands
  /// is, a min if all operands are, a floor division if its dividend is.
  bool is_non_negative() const;

  /// Total order on factors, used for the normal form. Symbols compare by
  /// their names as strings, so that output does not depend on the order
  /// in which strings were interned.
  /// \return negative, zero or positive value as for `std::string::compare`
  int compare(const bound_factort &other) const;

  bool operator<(const bound_factort &other) const
  {
    return compare(other) < 0;
  }

  bool operator==(const bound_factort &other) const
  {
    return compare(other) == 0;
  }

private:
  friend class bound_exprt;
  friend bound_exprt max(std::vector<bound_exprt>);
  friend bound_exprt min(std::vector<bound_exprt>);
  friend bound_exprt floor_div(const bound_exprt &, const mp_integer &);

  bound_factort(
    kindt kind,
    irep_idt name,
    std::vector<bound_exprt> operands,
    mp_integer divisor);

  kindt kind_;
  irep_idt name_;
  std::vector<bound_exprt> operands_;
  mp_integer divisor_;
};

/// A symbolic bound expression in normal form; see the file documentation.
class bound_exprt
{
public:
  /// A product of factors, mapping each factor to its (positive) exponent.
  using monomialt = std::map<bound_factort, std::size_t>;
  /// A sum of monomials, mapping each monomial to its (non-zero)
  /// coefficient. The empty monomial is the constant term.
  using polynomialt = std::map<monomialt, mp_integer>;

  /// Constructs the constant 0.
  bound_exprt() = default;

  /// \param value: the constant
  /// \return the integer constant \p value
  static bound_exprt constant(const mp_integer &value);

  /// \param name: name of a symbolic constant, denoting a natural number
  /// \return the expression consisting of the symbol \p name
  static bound_exprt symbol(const irep_idt &name);

  /// \return the expression denoting infinity (an unknown bound)
  static bound_exprt infinity();

  /// \param polynomial: monomials of normalised factors, with coefficients
  /// \return the expression for \p polynomial; zero coefficients are dropped
  static bound_exprt from_polynomial(polynomialt polynomial);

  bool is_infinity() const
  {
    return infinite;
  }

  /// True if the expression is the integer constant 0.
  bool is_zero() const
  {
    return !infinite && terms.empty();
  }

  /// True if the expression is an integer constant.
  bool is_constant() const;

  /// \return the value of a constant expression, or an empty optional
  std::optional<mp_integer> constant_value() const;

  /// The polynomial of a finite expression.
  const polynomialt &polynomial() const
  {
    return terms;
  }

  /// True if the expression is syntactically known to be non-negative:
  /// infinity, or all coefficients are non-negative and all factors are
  /// non-negative.
  bool is_non_negative() const;

  /// Total order on expressions, used for the normal form and for maps.
  /// \return negative, zero or positive value
  int compare(const bound_exprt &other) const;

  bool operator==(const bound_exprt &other) const
  {
    return compare(other) == 0;
  }

  bool operator!=(const bound_exprt &other) const
  {
    return compare(other) != 0;
  }

  bool operator<(const bound_exprt &other) const
  {
    return compare(other) < 0;
  }

  bound_exprt &operator+=(const bound_exprt &other);
  bound_exprt &operator*=(const bound_exprt &other);

  /// Subtraction is only defined if \p other is finite.
  bound_exprt &operator-=(const bound_exprt &other);

  /// Evaluates the expression.
  /// \param valuation: value of every symbol occurring in the expression
  /// \return the value, or an empty optional for infinity
  std::optional<mp_integer>
  evaluate(const std::map<irep_idt, mp_integer> &valuation) const;

  /// \return a human-readable representation, e.g. "2 * n + max(m1, m2)"
  std::string to_string() const;

private:
  friend class bound_factort;
  friend bound_exprt max(std::vector<bound_exprt>);
  friend bound_exprt min(std::vector<bound_exprt>);
  friend bound_exprt floor_div(const bound_exprt &, const mp_integer &);

  static bound_exprt from_factor(bound_factort factor);
  static void
  add_term(polynomialt &dest, const monomialt &monomial, const mp_integer &c);
  static monomialt multiply(const monomialt &a, const monomialt &b);

  bool infinite = false;
  polynomialt terms;
};

bound_exprt operator+(bound_exprt a, const bound_exprt &b);
bound_exprt operator-(bound_exprt a, const bound_exprt &b);
bound_exprt operator*(bound_exprt a, const bound_exprt &b);
bound_exprt operator+(bound_exprt a, const mp_integer &b);
bound_exprt operator-(bound_exprt a, const mp_integer &b);
bound_exprt operator*(const mp_integer &a, bound_exprt b);

/// Maximum of a non-empty list of expressions.
bound_exprt max(std::vector<bound_exprt> operands);
/// Maximum of two expressions.
bound_exprt max(const bound_exprt &a, const bound_exprt &b);
/// Minimum of a non-empty list of expressions.
bound_exprt min(std::vector<bound_exprt> operands);
/// Minimum of two expressions.
bound_exprt min(const bound_exprt &a, const bound_exprt &b);

/// \param dividend: the expression to divide
/// \param divisor: a positive constant
/// \return floor(dividend / divisor)
bound_exprt floor_div(const bound_exprt &dividend, const mp_integer &divisor);

std::ostream &operator<<(std::ostream &out, const bound_exprt &expr);

/// Polynomial degree of an expression in its symbols, as an upper-bound
/// asymptotic class (our proposal, loopus-spec Sect. 4; [T] does not say
/// how loopus classified bounds): a symbol has degree 1, a constant degree
/// 0, a monomial the sum of the degrees of its factors (with
/// multiplicity), a sum or max the maximum, a min the minimum, and a floor
/// division the degree of its dividend.
/// \return the degree, or an empty optional for infinity
std::optional<std::size_t> asymptotic_degree(const bound_exprt &expr);

/// Compares the asymptotic classes of two expressions by their
/// asymptotic_degree, with infinity above every polynomial class.
/// \return negative if \p a is in a lower class than \p b, zero if both are
///   in the same class, positive otherwise
int compare_asymptotic_degree(const bound_exprt &a, const bound_exprt &b);

/// \return "O(1)", "O(n)", "O(n^d)" for d >= 2, or "unbounded" for
///   infinity, where n stands for the maximum of the symbols
std::string complexity_class(const bound_exprt &expr);

#endif // CPROVER_BOUND_ANALYSIS_BOUND_EXPR_H
