/*******************************************************************\

Module: Unit tests for exact polynomials in the binomial basis

Author: Kiro

\*******************************************************************/

/// \file
/// Unit tests for newton_polynomialt

#include <goto-instrument/accelerate/newton_polynomial.h>
#include <testing-utils/use_catch.h>

using polyt = newton_polynomialt;

/// The power-basis coefficient of n^m with no atoms.
static rationalt power_coefficient(const polyt &p, std::size_t m)
{
  const auto basis = p.power_basis();
  const auto it = basis.find(m);
  if(it == basis.end())
    return rationalt{0};
  const auto jt = it->second.find(polyt::monomialt{});
  return jt == it->second.end() ? rationalt{0} : jt->second;
}

static rationalt fraction(int numerator, int denominator)
{
  rationalt result{numerator};
  result /= rationalt{denominator};
  return result;
}

TEST_CASE("Binomial basis arithmetic", "[core][goto-instrument][accelerate]")
{
  SECTION("Products of binomials")
  {
    // n^2 = 2 C(n, 2) + C(n, 1)
    const polyt n = polyt::binomial(1);
    const polyt square = n * n;
    REQUIRE(square.degree() == 2);
    REQUIRE(square.coefficient(2).at({}) == 2);
    REQUIRE(square.coefficient(1).at({}) == 1);

    // C(n, 2) * C(n, 3) at n = 0..9 equals the product of the values
    const polyt product = polyt::binomial(2) * polyt::binomial(3);
    for(std::size_t value = 0; value < 10; ++value)
    {
      REQUIRE(
        product.evaluate(value, {}) == polyt::binomial_coefficient(value, 2) *
                                         polyt::binomial_coefficient(value, 3));
    }
  }

  SECTION("Summation: triangular numbers and sums of squares")
  {
    // sum_{t < n} t = n (n - 1) / 2
    const polyt triangular = polyt::binomial(1).summation();
    REQUIRE(power_coefficient(triangular, 2) == fraction(1, 2));
    REQUIRE(power_coefficient(triangular, 1) == fraction(-1, 2));
    REQUIRE(power_coefficient(triangular, 0) == rationalt{0});

    // sum_{t < n} t^2 = n (n - 1) (2n - 1) / 6 = n^3/3 - n^2/2 + n/6
    const polyt t = polyt::binomial(1);
    const polyt squares = (t * t).summation();
    REQUIRE(squares.degree() == 3);
    REQUIRE(power_coefficient(squares, 3) == fraction(1, 3));
    REQUIRE(power_coefficient(squares, 2) == fraction(-1, 2));
    REQUIRE(power_coefficient(squares, 1) == fraction(1, 6));
    REQUIRE(squares.evaluate(3000, {}) == mp_integer{8995500500});
  }

  SECTION("Shift and difference")
  {
    const polyt t = polyt::binomial(1);
    const polyt cube = t * t * t;
    const polyt shifted = cube.shift();
    for(std::size_t value = 0; value < 6; ++value)
      REQUIRE(shifted.evaluate(value, {}) == cube.evaluate(value + 1, {}));

    polyt difference = shifted;
    difference -= cube;
    REQUIRE(difference == cube.difference());
  }

  SECTION("Atoms and substitution")
  {
    // s(n) = s + i n + C(n, 2) solves s' = s + i, i' = i + 1
    const polyt s = polyt::atom(0);
    const polyt i = polyt::atom(1);
    polyt i_n = i;
    i_n += polyt::binomial(1);
    polyt s_n = s;
    s_n += i_n.summation();
    REQUIRE(s_n.evaluate(3000, {0, 0}) == mp_integer{4498500});
    REQUIRE(s_n.evaluate(4, {5, 7}) == mp_integer{5 + 7 + 8 + 9 + 10});

    // The recurrence holds: s(n + 1) = s(n) + i(n)
    polyt update = s;
    update += i;
    const polyt stepped = update.substitute({{0, s_n}, {1, i_n}});
    REQUIRE(stepped == s_n.shift());

    // m * n for a loop-invariant m
    polyt m_n = polyt::atom(2).summation();
    REQUIRE(m_n.evaluate(10, {0, 0, 7}) == 70);
  }

  SECTION("Monotonicity")
  {
    const auto unsigned_atoms = [](std::size_t) { return true; };
    const auto signed_atoms = [](std::size_t) { return false; };

    // s + i n + C(n, 2) is non-decreasing for i >= 0 ...
    polyt s_n = polyt::atom(0);
    polyt i_n = polyt::atom(1);
    i_n += polyt::binomial(1);
    s_n += i_n.summation();
    REQUIRE(s_n.is_monotone(unsigned_atoms));
    // ... but not provably monotone for a signed i
    REQUIRE_FALSE(s_n.is_monotone(signed_atoms));

    // affine polynomials are monotone for any sign of the slope
    polyt affine = polyt::atom(0);
    affine += polyt::atom(1) * polyt::binomial(1);
    REQUIRE(affine.is_monotone(signed_atoms));

    // -C(n, 2) is non-increasing
    REQUIRE((-polyt::binomial(2)).is_monotone(signed_atoms));

    // C(n, 2) - 3 C(n, 1) decreases, then increases
    polyt dip = polyt::binomial(2);
    dip -= polyt::constant(3) * polyt::binomial(1);
    REQUIRE_FALSE(dip.is_monotone(unsigned_atoms));
  }
}
