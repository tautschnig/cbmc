/*******************************************************************\
 Module: Unit tests for variable/sensitivity/abstract_object::merge
 Author: DiffBlue Limited
\*******************************************************************/

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/interval.h>

#include <testing-utils/use_catch.h>

#define V(X) (bvrep2integer(X.get(ID_value).c_str(), 32, true))
#define V_(X) (bvrep2integer(X.c_str(), 32, true))
#define CEV(X) (from_integer(mp_integer(X), signedbv_typet(32)))

SCENARIO("add interval domain", "[core][analyses][interval][add]")
{
  GIVEN("Two simple signed intervals")
  {
    WHEN("Both are positive [2,4]+[6,8]")
    {
      constant_interval_exprt left(CEV(2), CEV(4));
      constant_interval_exprt right(CEV(6), CEV(8));

      constant_interval_exprt result =
        constant_interval_exprt::plus(left, right);

      THEN("Domain is consistent")
      {
        REQUIRE(V(left.get_lower()) == 2);
        REQUIRE(V(left.get_upper()) == 4);
        REQUIRE(V(right.get_lower()) == 6);
        REQUIRE(V(right.get_upper()) == 8);
      }

      THEN("The result is [8, 12]")
      {
        REQUIRE(V(result.get_lower()) == 8);
        REQUIRE(V(result.get_upper()) == 12);
      }

      AND_WHEN("Incrementing the interval")
      {
        const auto incremented = left.increment();

        THEN("The result is correct")
        {
          REQUIRE(V(incremented.get_lower()) == 3);
          REQUIRE(V(incremented.get_upper()) == 5);
        }
      }
    }

    WHEN("One contains infinite [2,4]+[6,INF]")
    {
      constant_interval_exprt left(CEV(2), CEV(4));
      constant_interval_exprt right(
        CEV(6), max_value_exprt(signedbv_typet(32)));

      constant_interval_exprt result =
        constant_interval_exprt::plus(left, right);

      THEN("Domain is consistent")
      {
        REQUIRE(V(left.get_lower()) == 2);
        REQUIRE(V(left.get_upper()) == 4);
        REQUIRE(V(right.get_lower()) == 6);
        REQUIRE(right.has_no_upper_bound());
      }

      CAPTURE(result);

      THEN("The result is [8, MAX]")
      {
        REQUIRE(V(result.get_lower()) == 8);
        REQUIRE(result.has_no_upper_bound());
      }
    }

    WHEN("Both contain infinite [2,INF]+[6,INF]")
    {
      constant_interval_exprt left(CEV(2), max_value_exprt(signedbv_typet(32)));
      constant_interval_exprt right(
        CEV(6), max_value_exprt(signedbv_typet(32)));

      constant_interval_exprt result =
        constant_interval_exprt::plus(left, right);

      THEN("Domain is consistent")
      {
        REQUIRE(V(left.get_lower()) == 2);
        REQUIRE(left.has_no_upper_bound());
        REQUIRE(V(right.get_lower()) == 6);
        REQUIRE(right.has_no_upper_bound());
      }

      CAPTURE(result);

      THEN("The result is [8, MAX]")
      {
        REQUIRE(V(result.get_lower()) == 8);
        REQUIRE(result.has_no_upper_bound());
      }
    }
  }
}

TEST_CASE("interval::plus wraps around", "[core][analyses][interval][add]")
{
  const unsignedbv_typet u8{8};
  const signedbv_typet s8{8};
  const auto u = [&u8](int x) { return from_integer(x, u8); };
  const auto s = [&s8](int x) { return from_integer(x, s8); };
  const auto value = [](const exprt &bound)
  { return numeric_cast_v<mp_integer>(to_constant_expr(bound)); };

  SECTION("Both bounds wrap around: [250, 252] + [10, 10] = [4, 6]")
  {
    const auto result = constant_interval_exprt::plus(
      constant_interval_exprt{u(250), u(252)},
      constant_interval_exprt::singleton(u(10)));
    REQUIRE(value(result.get_lower()) == 4);
    REQUIRE(value(result.get_upper()) == 6);
  }

  SECTION("Only the upper bound wraps around: [250, 252] + [0, 5] is top")
  {
    const auto result = constant_interval_exprt::plus(
      constant_interval_exprt{u(250), u(252)},
      constant_interval_exprt{u(0), u(5)});
    REQUIRE(result.is_top());
  }

  SECTION("Signed: [120, 125] + [10, 10] = [-126, -121]")
  {
    const auto result = constant_interval_exprt::plus(
      constant_interval_exprt{s(120), s(125)},
      constant_interval_exprt::singleton(s(10)));
    REQUIRE(value(result.get_lower()) == -126);
    REQUIRE(value(result.get_upper()) == -121);
  }

  SECTION("Unsigned top plus a constant is top")
  {
    const auto result = constant_interval_exprt::plus(
      constant_interval_exprt::top(u8),
      constant_interval_exprt::singleton(u(44)));
    REQUIRE(result.is_top());
  }

  SECTION("Signed: [120, 125] + [0, 5] is top")
  {
    const auto result = constant_interval_exprt::plus(
      constant_interval_exprt{s(120), s(125)},
      constant_interval_exprt{s(0), s(5)});
    REQUIRE(result.is_top());
  }
}
