/*******************************************************************\

Module: Loop Acceleration

Author: Kiro

\*******************************************************************/

/// \file
/// Exact closed forms for loop paths with triangular polynomial updates

#ifndef CPROVER_GOTO_INSTRUMENT_ACCELERATE_CLOSED_FORM_SOLVER_H
#define CPROVER_GOTO_INSTRUMENT_ACCELERATE_CLOSED_FORM_SOLVER_H

#include <util/namespace.h>
#include <util/std_expr.h>

#include "newton_polynomial.h"
#include "path.h"
#include "polynomial.h"

#include <map>
#include <set>
#include <vector>

/// Computes exact closed forms for the scalar variables of a loop path whose
/// updates are triangular and polynomial.
///
/// The path is executed symbolically once, which yields for every assigned
/// variable x its value at the end of an iteration as an expression u_x over
/// the values at the start of the iteration. A variable x is solved if
/// u_x = x + p with p a polynomial (integer coefficients, operators +, -, *,
/// integer casts) over constants, loop-invariant values and variables that
/// are themselves solved, and x does not occur in p. Its closed form after n
/// iterations is then X(n) = x + sum_{t < n} p(Y(t)), computed exactly in the
/// binomial basis (see newton_polynomialt).
///
/// The closed forms are exact modulo 2^w for a w-bit variable for every n:
/// the bit-vector update is the image of the integer update under reduction
/// modulo 2^w, because +, -, * are ring operations and every loop-varying
/// value whose cast widens it is rejected (see to_polynomial). The closed
/// forms are emitted as expressions that are exact whenever their own
/// arithmetic does not overflow, which the accelerator assumes.
class closed_form_solvert
{
public:
  /// \param ns: namespace
  /// \param loop_counter: the symbol that stands for the number of
  ///   iterations
  closed_form_solvert(const namespacet &ns, const exprt &loop_counter)
    : ns(ns), loop_counter(loop_counter)
  {
  }

  /// Compute closed forms for the variables updated on \p path.
  /// \param path: the loop path
  void solve(const patht &path);

  /// \param target: a variable assigned on the path
  /// \return true iff \p target has an exact closed form
  bool has_closed_form(const exprt &target) const;

  /// \param target: a variable with an exact closed form
  /// \return true iff the closed form of \p target has degree 2 or more in
  ///   the iteration count, i.e. contains a binomial C(n, k) with k >= 2
  bool is_nonlinear(const exprt &target) const;

  /// Represent the closed form of \p target as a polynomialt for the existing
  /// acceleration code. Monomials have integer coefficients; the binomial
  /// C(n, 1) is the loop counter itself, and each C(n, k) for k >= 2 is a
  /// term whose "variable" is an expression computing the binomial in a
  /// signed bit-vector type at least twice as wide as the values involved,
  /// as n (n - 1) ... (n - k + 1) / k!. That division is exact whenever the
  /// product does not overflow.
  /// \param target: a variable with an exact closed form
  /// \param [out] result: the closed form
  /// \return false if a coefficient does not fit the polynomialt
  ///   representation
  bool to_polynomial(const exprt &target, polynomialt &result) const;

  /// \param target: a variable with an exact closed form
  /// \return the closed form
  const newton_polynomialt &closed_form(const exprt &target) const;

  /// \param index: index of an atom
  /// \return the expression that the atom stands for
  const exprt &atom_expr(std::size_t index) const
  {
    return atoms.at(index);
  }

  /// Decide symbolically whether the iterations at which \p path is
  /// feasible form an interval, given that the closed forms of all variables
  /// read on the path are exact. If so, the path is feasible at all
  /// iterations 0 <= j < n if it is feasible at iterations 0 and n - 1, and
  /// the accelerator need not quantify over j. See the definition for the
  /// argument and its assumptions.
  /// \param path: the path that was passed to solve
  /// \return true if the property could be shown
  bool feasible_iterations_form_interval(const patht &path);

  /// \return the condition under which the result of the last call of
  ///   feasible_iterations_form_interval holds, over the loop counter and
  ///   the values before the loop; true if there is none
  exprt side_condition() const;

  /// The closed forms of updates that widen a loop-varying value, e.g.
  /// `long s; int i; s += i;`, are exact only while the widened value is in
  /// the range of its type at every iteration 0 <= t < n. The value is
  /// monotone in t (solve rejects the update otherwise), so it suffices that
  /// it is in range at the first and the last iteration.
  /// \return that condition over the loop counter and the values before the
  ///   loop, computed in a wide signed type whose own arithmetic must not
  ///   overflow; true if there is none
  exprt exactness_condition() const;

  /// Classification of a Boolean condition as a function of the iteration.
  enum class shapet
  {
    CONSTANT,
    /// once true, true at all later iterations
    UP,
    /// once false, false at all later iterations
    DOWN,
    /// true at an interval of iterations
    INTERVAL,
    UNKNOWN
  };

  /// Classify a single condition over the values at the start of an
  /// iteration of the path that was passed to solve, by the argument of
  /// feasible_iterations_form_interval applied to \p condition alone: if the
  /// result is UP, DOWN or INTERVAL, then \p condition holds at all
  /// iterations 0 <= j < n if it holds at iterations 0 and n - 1, its
  /// arithmetic does not overflow there, and side_condition() holds.
  /// \param condition: a condition over the values at the start of an
  ///   iteration
  /// \return the shape of \p condition; UNKNOWN if it reads a variable
  ///   without a closed form or a sub-term that is not monotone
  shapet condition_shape(const exprt &condition);

protected:
  const namespacet &ns;
  const exprt loop_counter;

  /// The atoms of all polynomials: loop-invariant expressions, and the
  /// values of assigned variables at the start of the iteration (for closed
  /// forms: before the loop).
  std::vector<exprt> atoms;
  std::map<exprt, std::size_t> atom_index;

  /// Symbols assigned on the path.
  std::set<irep_idt> modified;
  /// True if the path writes to memory other than through a symbol.
  bool writes_memory = false;
  /// True if the path contains instructions that symbolic execution does
  /// not support.
  bool unsupported = false;
  /// Values of the assigned symbols at the end of the path, over the values
  /// at its start.
  std::map<irep_idt, exprt> final_state;
  /// Path conditions over the values at the start of the iteration.
  std::vector<exprt> conditions;

  /// The closed forms of the solved symbols.
  std::map<irep_idt, newton_polynomialt> closed_forms;

  /// Arithmetic sub-terms collected by to_polynomial in checking mode.
  std::vector<newton_polynomialt> *subterms = nullptr;

  /// A value that a widening cast reads: its polynomial over the atoms (or,
  /// once solved, in the iteration) must stay in the range of its type.
  struct range_obligationt
  {
    newton_polynomialt value;
    typet type;
  };
  /// Collects the obligations of the update that to_polynomial converts.
  std::vector<range_obligationt> *obligations = nullptr;
  /// The obligations of each update, over the atoms.
  std::map<irep_idt, std::vector<range_obligationt>> obligations_of;
  /// The obligations of the solved variables, in the iteration.
  std::vector<range_obligationt> range_obligations;

  void execute(const patht &path);
  exprt substitute(const exprt &expr) const;
  bool is_loop_invariant(const exprt &expr) const;
  std::size_t get_atom(const exprt &expr);
  bool atom_is_non_negative(std::size_t index) const;

  /// Convert \p expr to a polynomial over the atoms.
  /// \param expr: integer-typed expression over the values at the start of
  ///   the iteration
  /// \param precision: number of low-order bits of the value of \p expr
  ///   that must be determined by the integer polynomial
  /// \param [out] result: the polynomial
  /// \return false if \p expr is not polynomial
  bool to_polynomial(
    const exprt &expr,
    std::size_t precision,
    newton_polynomialt &result);

  shapet classify(const exprt &condition, bool negated);
  shapet classify_relation(const exprt &relation, bool negated);
  shapet classify_overflow(const exprt &overflow, bool negated);

  /// Forward differences of polynomials of degree 2 that must have the same
  /// sign at the first and the last iteration.
  std::vector<newton_polynomialt> side_conditions;

  /// Decide whether \p p is monotone on the iterations of the path, possibly
  /// recording a side condition.
  bool monotone_on_iterations(const newton_polynomialt &p);

  /// \return an expression for \p polynomial at iteration \p n, computed in
  ///   a signed type wide enough for its values
  /// \param polynomial: polynomial in the iteration
  /// \param n: the iteration
  /// \param min_width: minimum width of the result type
  exprt to_wide_expr(
    const newton_polynomialt &polynomial,
    const exprt &n,
    std::size_t min_width = 0) const;

  /// The closed forms by atom index, for substitution.
  std::map<std::size_t, newton_polynomialt> substitution;
  /// Convert to a polynomial in n, substituting closed forms.
  bool to_polynomial_in_n(const exprt &expr, newton_polynomialt &result);
};

#endif // CPROVER_GOTO_INSTRUMENT_ACCELERATE_CLOSED_FORM_SOLVER_H
