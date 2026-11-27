/*******************************************************************\

Module: Unit tests for the satisfiability checks of ITS constraints

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for the satisfiability checks of ITS constraints

#include <util/message.h>

#include <bound-analysis/its_solver.h>
#include <testing-utils/use_catch.h>

/// Adds a variable named \p name with range [\p lower, \p upper] to \p its.
static its_polynomialt add_variable(
  itst &its,
  const std::string &name,
  std::optional<mp_integer> lower,
  std::optional<mp_integer> upper)
{
  its_variable_infot info;
  info.name = name;
  info.range = its_intervalt{std::move(lower), std::move(upper)};
  return its_polynomialt::variable(its.add_variable(std::move(info)));
}

static its_polynomialt c(int value)
{
  return its_polynomialt::constant(mp_integer{value});
}

TEST_CASE("ITS solver", "[core][bound-analysis][its-solver]")
{
  itst its;
  const mp_integer max_int{2147483647};
  const mp_integer min_int = -max_int - 1;
  const its_polynomialt x = add_variable(its, "x", min_int, max_int);
  const its_polynomialt y = add_variable(its, "y", min_int, max_int);
  const its_polynomialt z = add_variable(its, "z", min_int, max_int);
  const its_polynomialt u = add_variable(its, "u", mp_integer{0}, max_int);
  const its_polynomialt unbounded = add_variable(its, "w", {}, {});
  null_message_handlert message_handler;
  its_solvert solver{its, message_handler};
  using resultt = its_solvert::resultt;

  SECTION("Syntactic contradictions need no SAT call")
  {
    its_conjunctiont premise;
    premise.add(its_constraintt::ge(x, c(1)));
    REQUIRE(
      solver.check(premise, {its_constraintt::le(x, c(0))}) ==
      resultt::UNSATISFIABLE);
    REQUIRE(solver.implies(premise, its_constraintt::ge(x, c(0))));
    REQUIRE(solver.statistics().sat_calls == 0);
  }

  SECTION("Relational reasoning by bit-blasting")
  {
    // x > y > z implies x - z >= 2
    its_conjunctiont premise;
    premise.add(its_constraintt::gt(x, y));
    premise.add(its_constraintt::gt(y, z));
    REQUIRE(solver.implies(premise, its_constraintt::ge(x - z, c(2))));
    REQUIRE_FALSE(solver.implies(premise, its_constraintt::ge(x - z, c(3))));
    REQUIRE(solver.statistics().sat_calls >= 1);
    REQUIRE(solver.check(premise, {}) == resultt::SATISFIABLE);
  }

  SECTION("Ranges are respected and arithmetic does not wrap")
  {
    // u >= 0 by its range; x = max_int and x + 1 > x would wrap in 32 bits
    REQUIRE(solver.implies({}, its_constraintt::ge(u, c(0))));
    its_conjunctiont premise;
    premise.add(its_constraintt::eq(x, its_polynomialt::constant(max_int)));
    REQUIRE(solver.implies(premise, its_constraintt::gt(x + c(1), x)));
    REQUIRE(solver.implies(
      premise,
      its_constraintt::ge(x + c(1), its_polynomialt::constant(max_int + 1))));
  }

  SECTION("Non-linear constraints")
  {
    // no integer squares to 2; 3 * 3 = 9
    REQUIRE(
      solver.check({}, {its_constraintt::eq(x * x, c(2))}) ==
      resultt::UNSATISFIABLE);
    REQUIRE(
      solver.check({}, {its_constraintt::eq(x * x, c(9))}) ==
      resultt::SATISFIABLE);
  }

  SECTION("Fixed values")
  {
    // the quotient of 128 / 2 as the ITS encodes it: 2q + r = 128, 0 <= r <= 1
    its_conjunctiont premise;
    premise.add(its_constraintt::eq(c(2) * x + y, c(128)));
    premise.add(its_constraintt::ge(y, c(0)));
    premise.add(its_constraintt::le(y, c(1)));
    REQUIRE(solver.fixed_value(premise, 0) == mp_integer{64});
    REQUIRE(solver.fixed_value(premise, 1) == mp_integer{0});
    REQUIRE_FALSE(solver.fixed_value(premise, 2).has_value());
  }

  SECTION("Variables without a finite range")
  {
    // a premise over w is dropped, so only "unknown" or a weaker answer
    // results; a query over w is unknown
    its_conjunctiont premise;
    premise.add(its_constraintt::ge(unbounded, c(1)));
    REQUIRE(
      solver.check(premise, {its_constraintt::le(unbounded - x, c(0))}) ==
      resultt::UNKNOWN);
    REQUIRE(
      solver.check(premise, {its_constraintt::ge(x, c(0))}) ==
      resultt::SATISFIABLE);
  }
}
