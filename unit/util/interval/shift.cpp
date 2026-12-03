/*******************************************************************\
 Module: Unit tests for variable/sensitivity/abstract_object::merge
 Author: DiffBlue Limited
\*******************************************************************/

#include <testing-utils/use_catch.h>

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/interval.h>

#define V(X) (bvrep2integer(X.get(ID_value).c_str(), 32, true))
#define V_(X) (bvrep2integer(X.c_str(), 32, true))
#define CEV(X) (from_integer(mp_integer(X), signedbv_typet(32)))
#define UEV(X) (from_integer(mp_integer(X), unsignedbv_typet(32)))

TEST_CASE("shift interval domain", "[core][analyses][interval][shift]")
{
  SECTION("Left shift")
  {
    REQUIRE(
      constant_interval_exprt::left_shift(
        constant_interval_exprt::singleton(CEV(5)),
        constant_interval_exprt::singleton(CEV(1))) ==
      constant_interval_exprt::singleton(CEV(10)));

    const constant_interval_exprt four_to_eight(CEV(4), CEV(8));
    const constant_interval_exprt one =
      constant_interval_exprt::singleton(CEV(1));
    REQUIRE(
      constant_interval_exprt::left_shift(four_to_eight, one) ==
      constant_interval_exprt(CEV(8), CEV(16)));

    const constant_interval_exprt negative_one =
      constant_interval_exprt::singleton(CEV(-1));
    REQUIRE(constant_interval_exprt::left_shift(four_to_eight, negative_one)
              .is_top());
  }
  SECTION("Right shift")
  {
    REQUIRE(
      constant_interval_exprt::right_shift(
        constant_interval_exprt::singleton(CEV(5)),
        constant_interval_exprt::singleton(CEV(1))) ==
      constant_interval_exprt::singleton(CEV(2)));

    const constant_interval_exprt four_to_eight(CEV(4), CEV(8));
    const constant_interval_exprt one =
      constant_interval_exprt::singleton(CEV(1));
    REQUIRE(
      constant_interval_exprt::right_shift(four_to_eight, one) ==
      constant_interval_exprt(CEV(2), CEV(4)));

    const constant_interval_exprt negative_one =
      constant_interval_exprt::singleton(CEV(-1));
    REQUIRE(constant_interval_exprt::right_shift(four_to_eight, negative_one)
              .is_top());
  }
  SECTION("Left shift by a distance of another type")
  {
    // int << unsigned int, as in 1 << n with unsigned n
    const auto one = constant_interval_exprt::singleton(CEV(1));
    const auto any_distance =
      constant_interval_exprt::top(unsignedbv_typet(32));
    const auto shifted = constant_interval_exprt::left_shift(one, any_distance);
    REQUIRE(shifted.type() == signedbv_typet(32));
    REQUIRE(shifted.is_top());

    const constant_interval_exprt zero_to_three(UEV(0), UEV(3));
    REQUIRE(
      constant_interval_exprt::left_shift(one, zero_to_three) ==
      constant_interval_exprt(CEV(1), CEV(8)));
  }
  SECTION("Left shift that wraps around")
  {
    // 2 << 30 wraps around to INT_MIN, and 2 << 31 to 0
    const constant_interval_exprt one_to_two(CEV(1), CEV(2));
    const constant_interval_exprt thirty_to_thirty_one(CEV(30), CEV(31));
    REQUIRE(
      constant_interval_exprt::left_shift(one_to_two, thirty_to_thirty_one)
        .is_top());

    // [-2, 1] << 1 does not wrap around
    const constant_interval_exprt minus_two_to_one(CEV(-2), CEV(1));
    REQUIRE(
      constant_interval_exprt::left_shift(
        minus_two_to_one, constant_interval_exprt::singleton(CEV(1))) ==
      constant_interval_exprt(CEV(-4), CEV(2)));
  }
  SECTION("Right shift by a distance of another type")
  {
    // int >> unsigned int: distances of at least the width yield 0 or -1
    const constant_interval_exprt minus_eight_to_eight(CEV(-8), CEV(8));
    const auto any_distance =
      constant_interval_exprt::top(unsignedbv_typet(32));
    const auto shifted =
      constant_interval_exprt::right_shift(minus_eight_to_eight, any_distance);
    REQUIRE(shifted.type() == signedbv_typet(32));
    REQUIRE(shifted == minus_eight_to_eight);

    const constant_interval_exprt one_to_two(UEV(1), UEV(2));
    REQUIRE(
      constant_interval_exprt::right_shift(minus_eight_to_eight, one_to_two) ==
      constant_interval_exprt(CEV(-4), CEV(4)));

    // [5, 9] >> [1, 2] rounds down: [1, 4]
    const constant_interval_exprt five_to_nine(CEV(5), CEV(9));
    REQUIRE(
      constant_interval_exprt::right_shift(five_to_nine, one_to_two) ==
      constant_interval_exprt(CEV(1), CEV(4)));
  }
}
