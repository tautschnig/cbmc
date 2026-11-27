/*******************************************************************\

Module: Unit tests for symbolic bound expressions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for symbolic bound expressions

#include <bound-analysis/bound_expr.h>
#include <testing-utils/use_catch.h>

static bound_exprt c(int value)
{
  return bound_exprt::constant(mp_integer{value});
}

static bound_exprt s(const char *name)
{
  return bound_exprt::symbol(name);
}

TEST_CASE("bound_exprt arithmetic normal form", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");
  const bound_exprt m = s("m");

  SECTION("neutral elements and constants")
  {
    REQUIRE(n + c(0) == n);
    REQUIRE(c(1) * n == n);
    REQUIRE(c(0) * n == c(0));
    REQUIRE((c(2) + c(3)).constant_value() == mp_integer{5});
    REQUIRE(c(0).is_zero());
    REQUIRE(bound_exprt{}.is_zero());
  }

  SECTION("commutativity, associativity, distributivity")
  {
    REQUIRE(n + m == m + n);
    REQUIRE(n * m == m * n);
    REQUIRE((n + m) * n == n * n + m * n);
    REQUIRE(n + n == c(2) * n);
    REQUIRE((n + c(1)) - c(1) == n);
    REQUIRE(n - n == c(0));
    REQUIRE((n + c(1)) * (n - c(1)) == n * n - c(1));
  }

  SECTION("printing")
  {
    REQUIRE(c(0).to_string() == "0");
    REQUIRE(c(-3).to_string() == "-3");
    REQUIRE((c(2) * n).to_string() == "2 * n");
    REQUIRE((n * n + c(1)).to_string() == "n^2 + 1");
    REQUIRE((n - c(1)).to_string() == "n - 1");
    REQUIRE((n * m + n).to_string() == "m * n + n");
    REQUIRE(bound_exprt::infinity().to_string() == "inf");
  }
}

TEST_CASE("bound_exprt max and min", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");
  const bound_exprt m1 = s("m1");
  const bound_exprt m2 = s("m2");

  SECTION("operands over naturals")
  {
    // [T] Table 3.4: max([n], [0]) = [n]; atoms denote natural numbers.
    REQUIRE(max(n, c(0)) == n);
    REQUIRE(max(c(0), n + c(0)) == n);
    REQUIRE(max(n * n, c(0)) == n * n);
    REQUIRE(max(c(3), c(5)) == c(5));
    REQUIRE(max(n, n + c(1)) == n + c(1));
    REQUIRE(min(n, n + c(1)) == n);
    REQUIRE(max(n, n) == n);
  }

  SECTION("non-dominated operands are kept")
  {
    const bound_exprt e = max(n - c(1), c(0));
    REQUIRE(e.to_string() == "max(n - 1, 0)");
    REQUIRE(max(m1, m2).to_string() == "max(m1, m2)");
    REQUIRE(max(m1, m2) == max(m2, m1));
    REQUIRE(min(c(1), n).to_string() == "min(n, 1)");
  }

  SECTION("flattening and common parts")
  {
    REQUIRE(max(max(m1, m2), n) == max(std::vector<bound_exprt>{m1, m2, n}));
    REQUIRE(min(min(m1, m2), n) == min(std::vector<bound_exprt>{m1, m2, n}));
    // [T] Table 3.3: 2[n] + max([m1], [m2])
    REQUIRE(max(c(2) * n + m1, c(2) * n + m2) == c(2) * n + max(m1, m2));
    REQUIRE((c(2) * n + max(m1, m2)).to_string() == "2 * n + max(m1, m2)");
  }

  SECTION("min(1, f) * f = f")
  {
    // [T] Table 3.5: min(1, [n]) x [n] = [n]
    REQUIRE(min(c(1), n) * n == n);
    REQUIRE(min(c(1), n) * max(n + c(0), c(0)) == n);
    REQUIRE(min(c(1), n) * n * n == n * n);
    // not applicable to a different factor
    REQUIRE(min(c(1), n) * m1 != m1);
  }

  SECTION("infinity")
  {
    const bound_exprt inf = bound_exprt::infinity();
    REQUIRE((n + inf).is_infinity());
    REQUIRE((n * inf).is_infinity());
    REQUIRE((c(0) * inf).is_zero());
    REQUIRE(max(n, inf).is_infinity());
    // [T] Table 3.10: min(inf, [n], inf) = [n]
    REQUIRE(min(std::vector<bound_exprt>{inf, n, inf}) == n);
    REQUIRE(min(inf, inf).is_infinity());
    REQUIRE((inf - n).is_infinity());
  }

  SECTION("domination through max, min, floor division and powers")
  {
    // max(m1, m2) <= m1 + m2 + 2n (each operand is)
    REQUIRE(min(m1 + m2 + c(2) * n, max(m1, m2)) == max(m1, m2));
    // n <= max(n - 1, 0) + 1 = max(n, 1)
    REQUIRE(min(max(n - c(1), c(0)) + c(1), n) == n);
    REQUIRE(max(max(n - c(1), c(0)) + c(1), n) == max(n - c(1), c(0)) + c(1));
    // min(n, 1) <= n
    REQUIRE(max(min(n, c(1)), n) == n);
    // floor((n + 2) / 3) <= n for natural n
    const bound_exprt third = floor_div(n + c(2), mp_integer{3});
    REQUIRE(min(n, third) == third);
    // n <= n^2 and 3 * n <= n^2 + 2 * n^2 for natural n; n <= n * m1 does
    // not hold for m1 = 0
    REQUIRE(min(n, n * n) == n);
    REQUIRE(min(c(3) * n, c(3) * n * n) == c(3) * n);
    REQUIRE(min(n, n * m1).to_string() == "min(m1 * n, n)");
    // a constant is not dominated by a symbol
    REQUIRE(min(c(1), n).to_string() == "min(n, 1)");
  }
}

TEST_CASE("bound_exprt floor division", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");
  REQUIRE(floor_div(c(7), mp_integer{2}) == c(3));
  REQUIRE(floor_div(c(-7), mp_integer{2}) == c(-4));
  REQUIRE(floor_div(n, mp_integer{1}) == n);
  REQUIRE(floor_div(c(4) * n, mp_integer{2}) == c(2) * n);
  REQUIRE(
    floor_div(n + c(1), mp_integer{2}).to_string() == "floor((n + 1) / 2)");
  // floor((2n + 3) / 2) = n + 1 + floor(1 / 2) = n + 1
  REQUIRE(floor_div(c(2) * n + c(3), mp_integer{2}) == n + c(1));
  REQUIRE(floor_div(bound_exprt::infinity(), mp_integer{3}).is_infinity());
}

TEST_CASE("bound_exprt evaluation", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");
  const bound_exprt m = s("m");
  const std::map<irep_idt, mp_integer> valuation{{"n", 5}, {"m", 2}};

  REQUIRE((n * max(n - c(1), c(0))).evaluate(valuation) == mp_integer{20});
  REQUIRE((max(n, m) + min(n, m)).evaluate(valuation) == mp_integer{7});
  REQUIRE(
    floor_div(n + c(1), mp_integer{2}).evaluate(valuation) == mp_integer{3});
  REQUIRE(!bound_exprt::infinity().evaluate(valuation).has_value());
}

TEST_CASE("bound_exprt asymptotic classification", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");
  const bound_exprt m = s("m");

  REQUIRE(complexity_class(c(0)) == "O(1)");
  REQUIRE(complexity_class(c(42)) == "O(1)");
  REQUIRE(complexity_class(n) == "O(n)");
  REQUIRE(complexity_class(c(2) * n + max(m, c(3))) == "O(n)");
  REQUIRE(complexity_class(n * max(n - c(1), c(0))) == "O(n^2)");
  REQUIRE(complexity_class(n * m * n + c(1)) == "O(n^3)");
  REQUIRE(complexity_class(min(n * n, m)) == "O(n)");
  REQUIRE(complexity_class(floor_div(n * n, mp_integer{2})) == "O(n^2)");
  REQUIRE(complexity_class(bound_exprt::infinity()) == "unbounded");

  REQUIRE(asymptotic_degree(n * n) == std::size_t{2});
  REQUIRE(compare_asymptotic_degree(n, n * n) < 0);
  REQUIRE(compare_asymptotic_degree(c(3) * n, n + c(1)) == 0);
  REQUIRE(compare_asymptotic_degree(bound_exprt::infinity(), n * n * n) > 0);
}
