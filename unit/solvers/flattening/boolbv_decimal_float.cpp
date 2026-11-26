/*******************************************************************\

Module: Unit tests of the conversions between the x87 extended format and
        decimal floating-point types

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests of the conversions between the x87 extended format and
/// _Decimal32 (lower_decimal_floating_point) of non-constant operands, solved
/// by boolbvt. The C front-end does not produce the x87 format (long double
/// on x86_64 is modelled as binary128), so that regression tests cannot cover
/// these conversions. The circuits for _Decimal64 differ in the sizes of
/// their tables only, which the regression tests of the conversions between
/// _Float128 and _Decimal64 cover.

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/message.h>
#include <util/std_expr.h>

#include <solvers/flattening/boolbv.h>
#include <solvers/sat/satcheck.h>
#include <testing-utils/empty_namespace.h>
#include <testing-utils/use_catch.h>

#include <optional>
#include <vector>

namespace
{
/// a conversion: the decimal rounding mode, the operand and the result, as
/// hexadecimal strings of their bits
struct caset
{
  int rounding_mode;
  const char *operand;
  const char *result;
};
} // namespace

// The results of libgcc (GCC 16.2 for x86_64, run with qemu-x86_64), which
// agree with the exact results (computed with rational arithmetic), from
// scripts/decimal_float_differential.py; it excludes unnormals and
// pseudo-zeros, for which libgcc's results are not their values.
// clang-format off
// decimal_float_differential.py generate-wide --seed 2026 --count 400 --binary
//   f80
// decimal_float_differential.py unit-table --ops fromflt,toflt --max-per-group
//   16 --widths 32 --sample --seed 2026
static const std::vector<caset> fromflt_32_f80 = {
  {0, "7fffc000000000000000", "7c000000"},
  {0, "4145c000000000000001", "78000000"},
  {1, "4147bfffffffffffffff", "77f8967f"},
  {0, "3ea7ffffffffffffffff", "0"},
  {3, "3ea8c000000000000001", "0"},
  {2, "3ea9c000000000000000", "1"},
  {4, "c146c000000000000001", "f8000000"},
  {2, "bea8bfffffffffffffff", "80000000"},
  {1, "40478000000000000000", "3a480ebe"},
  {3, "c04ba0db42237b95e2d4", "eeb0e2fa"},
  {2, "800080a822c2279e6933", "80000000"},
  {0, "c012de21289e0ec0e2e2", "ec8ad4b9"},
  {1, "bfb3c5c66445253676a6", "a41f3412"},
  {0, "40b08000000000000000", "4a1d3ae3"},
  {1, "73c49000000000000000", "77f8967f"},
  {3, "bf40ee1283286e0d2a24", "92da6cde"},
};
static const std::vector<caset> toflt_32_f80 = {
  {3, "3200000a", "3fff8000000000000000"},
  {1, "f8000000", "ffff8000000000000000"},
  {3, "7e0f4240", "7fffc000000000000000"},
  {0, "39ca236d", "4043d2b6c5c0a9d66a00"},
  {0, "4622e81b", "4095cd29b51db191e382"},
  {4, "d63ea349", "c100e2e4289517fd5650"},
  {3, "d63ea34b", "c100e2e42fd3b2607b9e"},
  {3, "1019c2b5", "3f2eb1cafec2e074e15e"},
  {2, "8c6e1048", "bf15fee3cf389b8fc60d"},
  {4, "334b68d3", "4018bc860f8000000000"},
  {2, "91000eaf", "bf2c9e58f9ce99cca1a5"},
  {4, "ec18967f", "c005c7fffeb074a771c9"},
  {3, "da8001f4", "c111d2d80db02aabd62b"},
  {4, "35000032", "40159896800000000000"},
  {1, "de00fba5", "c12ffcffbc5fa15d9bce"},
  {3, "2f0d1a94", "3ffbafe062abc6c2c790"},
};

// encodings of the x87 format that the IEEE 754 formats do not have, with
// libgcc's results except for the last pseudo-zero
static const std::vector<caset> x87_noncanonical_to_decimal32 = {
  // pseudo-denormal: the value of exponent 1
  {0, "8000000000000000", "0"},
  // pseudo-infinity and pseudo-NaN
  {0, "7fff0000000000000000", "78000000"},
  {0, "7fff4000000000000001", "7c000000"},
  // unnormal of value 0.5
  {0, "3fff4000000000000000", "32000005"},
  // pseudo-zeros: 0E0, as zero (libgcc's result depends on the exponent)
  {0, "3fff0000000000000000", "32800000"},
  {0, "c3ff0000000000000000", "b2800000"},
};
// clang-format on

static constant_exprt bits(const char *hex, const typet &type)
{
  const std::size_t width = to_bitvector_type(type).get_width();
  return constant_exprt{integer2bvrep(string2integer(hex, 16), width), type};
}

/// \return the entry \p get of the case of \p cases that \p index selects
template <typename F>
static exprt
select(const std::vector<caset> &cases, const symbol_exprt &index, F get)
{
  exprt result = get(cases.back());
  for(std::size_t i = cases.size() - 1; i-- > 0;)
  {
    result = if_exprt{
      equal_exprt{index, from_integer(i, index.type())}, get(cases[i]), result};
  }
  return result;
}

/// \return whether the conversion of the operand of a case, of type
///   \p source, to \p target can differ from the result of the case, for
///   the cases chosen by a nondeterministic index; with \p wrong, the result
///   of that case is flipped in its lowest bit
static decision_proceduret::resultt solve(
  const std::vector<caset> &cases,
  const typet &source,
  const typet &target,
  std::optional<std::size_t> wrong = {})
{
  null_message_handlert message_handler;
  satcheckt satcheck{message_handler};
  boolbvt solver{empty_namespace, satcheck, message_handler};

  const symbol_exprt index{"index", unsignedbv_typet{8}};
  solver << binary_relation_exprt{
    index, ID_lt, from_integer(cases.size(), index.type())};

  const exprt operand = select(
    cases,
    index,
    [&source](const caset &c) { return bits(c.operand, source); });
  const exprt rounding_mode = select(
    cases,
    index,
    [](const caset &c)
    { return from_integer(c.rounding_mode, signedbv_typet{32}); });
  const exprt expected = select(
    cases,
    index,
    [&](const caset &c)
    {
      const std::size_t width = to_bitvector_type(target).get_width();
      mp_integer value = string2integer(c.result, 16);
      if(wrong.has_value() && &c == &cases[*wrong])
        value = value % 2 == 0 ? value + 1 : value - 1;
      return constant_exprt{integer2bvrep(value, width), target};
    });

  solver << notequal_exprt{
    floatbv_typecast_exprt{operand, rounding_mode, target}, expected};
  return solver();
}

static bv_typet decimal_type(std::size_t width, const irep_idt &c_type)
{
  bv_typet result{width};
  result.set(ID_C_c_type, c_type);
  return result;
}

SCENARIO(
  "decimal_float_x87_conversions",
  "[core][solvers][flattening][boolbvt][decimal_float]")
{
  const typet x87 = ieee_float_spect::x86_80().to_type();
  const typet decimal32 = decimal_type(32, ID_gcc_decimal32);

  GIVEN("Conversions from the x87 extended format to _Decimal32")
  {
    std::vector<caset> cases = fromflt_32_f80;
    cases.insert(
      cases.end(),
      x87_noncanonical_to_decimal32.begin(),
      x87_noncanonical_to_decimal32.end());
    THEN("The results are libgcc's")
    {
      REQUIRE(
        solve(cases, x87, decimal32) ==
        decision_proceduret::resultt::D_UNSATISFIABLE);
    }
    THEN("A wrong result is found")
    {
      REQUIRE(
        solve(cases, x87, decimal32, 3) ==
        decision_proceduret::resultt::D_SATISFIABLE);
    }
  }

  GIVEN("Conversions from _Decimal32 to the x87 extended format")
  {
    THEN("The results are libgcc's")
    {
      REQUIRE(
        solve(toflt_32_f80, decimal32, x87) ==
        decision_proceduret::resultt::D_UNSATISFIABLE);
    }
    THEN("A wrong result is found")
    {
      REQUIRE(
        solve(toflt_32_f80, decimal32, x87, 5) ==
        decision_proceduret::resultt::D_SATISFIABLE);
    }
  }
}
