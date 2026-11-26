/*******************************************************************\

Module: Decimal floating-point constants

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Constants of the decimal floating-point types

#include "decimal_floating_point.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/expr_util.h>
#include <util/invariant.h>
#include <util/mathematical_types.h>
#include <util/namespace.h>
#include <util/simplify_expr.h>

#include <algorithm>

namespace
{
/// The parameters of a decimal interchange format (IEEE 754-2008, 3.5.2
/// table 3.6) and of its BID encoding (3.5.2, 3.5.3).
struct decimal_formatt
{
  explicit decimal_formatt(std::size_t _width) : width(_width)
  {
    PRECONDITION(width == 32 || width == 64 || width == 128);
    precision = width == 32 ? 7 : width == 64 ? 16 : 34;
    const mp_integer emax = width == 32 ? 96 : width == 64 ? 384 : 6144;
    // the exponent field has w + 2 bits, with w = 6, 8, 12
    exponent_bits = width == 32 ? 8 : width == 64 ? 10 : 14;
    bias = emax + precision - 2;
    // the exponent q of the integer coefficient satisfies
    // 1 - emax <= q + precision - 1 <= emax
    q_min = -bias;
    q_max = emax - precision + 1;
    // the coefficient bits when the two bits after the sign are not 11
    coefficient_bits = width - 1 - exponent_bits;
  }

  std::size_t width;
  std::size_t precision;
  std::size_t exponent_bits;
  std::size_t coefficient_bits;
  mp_integer bias, q_min, q_max;
};
} // namespace

/// \return the number of decimal digits of \p value, which is positive
static std::size_t number_of_digits(const mp_integer &value)
{
  PRECONDITION(value > 0);
  return integer2string(value).size();
}

/// \return \p value / 10^\p digits, rounded to nearest, ties to even
static mp_integer
round_off_digits(const mp_integer &value, const mp_integer &digits)
{
  PRECONDITION(value >= 0);
  PRECONDITION(digits >= 0);
  if(digits == 0)
    return value;
  // value < 10^digits / 2 rounds to 0; avoid computing huge powers of 10
  if(value == 0 || digits > number_of_digits(value))
    return 0;

  const mp_integer divisor = power(10, digits);
  mp_integer quotient = value / divisor;
  const mp_integer twice_remainder = (value % divisor) * 2;
  if(
    twice_remainder > divisor ||
    (twice_remainder == divisor && quotient % 2 == 1))
  {
    ++quotient;
  }
  return quotient;
}

constant_exprt bid_decimal_floating_point_constant(
  const mp_integer &coefficient,
  const mp_integer &exponent,
  const bv_typet &type)
{
  PRECONDITION(coefficient >= 0);
  const decimal_formatt format{type.get_width()};
  const mp_integer ten_to_precision = power(10, format.precision);

  mp_integer c = coefficient;
  mp_integer q = exponent;
  bool is_infinity = false;

  if(c == 0)
    q = std::min(std::max(q, format.q_min), format.q_max);
  else
  {
    // round once, to the precision or to the smallest exponent
    const std::size_t digits = number_of_digits(c);
    mp_integer target = q;
    if(digits > format.precision)
      target += digits - format.precision;
    target = std::max(target, format.q_min);
    c = round_off_digits(c, target - q);
    q = target;
    if(c == ten_to_precision)
    {
      c /= 10;
      ++q;
    }

    if(c != 0 && q > format.q_max)
    {
      // pad with zeros if the precision allows, otherwise overflow
      const mp_integer padding = q - format.q_max;
      if(number_of_digits(c) + padding > format.precision)
        is_infinity = true;
      else
      {
        c *= power(10, padding);
        q = format.q_max;
      }
    }
  }

  mp_integer bits;
  if(is_infinity)
    bits = mp_integer{0x1e} << (format.width - 6);
  else
  {
    const mp_integer biased_exponent = q + format.bias;
    if(c < power(2, format.coefficient_bits))
      bits = (biased_exponent << format.coefficient_bits) + c;
    else
    {
      // 11, the exponent, and the coefficient without its leading bits 100
      const std::size_t trailing_bits = format.coefficient_bits - 2;
      bits = (mp_integer{3} << (format.width - 3)) +
             (biased_exponent << trailing_bits) +
             (c - (mp_integer{4} << trailing_bits));
    }
  }

  return constant_exprt{integer2bvrep(bits, format.width), type};
}

bool decimal_floating_point_encoding_is_bid()
{
  const irep_idt &arch = config.ansi_c.arch;
  return arch != "powerpc" && arch != "ppc64" && arch != "ppc64le" &&
         arch != "s390" && arch != "s390x";
}

constant_exprt bid_decimal_floating_point_from_integer(
  const mp_integer &value,
  const bv_typet &type)
{
  if(value < 0)
  {
    return decimal_floating_point_negate(
      bid_decimal_floating_point_constant(-value, 0, type));
  }
  else
    return bid_decimal_floating_point_constant(value, 0, type);
}

std::optional<constant_exprt> bid_decimal_floating_point_from_integer_constant(
  const exprt &expr,
  const bv_typet &type,
  const namespacet &ns)
{
  if(!decimal_floating_point_encoding_is_bid())
    return {};

  const irep_idt &type_id = expr.type().id();
  exprt integer = expr;
  if(type_id == ID_c_enum_tag)
  {
    const c_enum_typet &enum_type =
      ns.follow_tag(to_c_enum_tag_type(expr.type()));
    if(enum_type.is_incomplete())
      return {};
    integer = typecast_exprt{expr, enum_type.underlying_type()};
  }
  else if(
    type_id != ID_signedbv && type_id != ID_unsignedbv &&
    type_id != ID_c_bool && type_id != ID_bool && type_id != ID_c_enum &&
    type_id != ID_c_bit_field)
  {
    return {};
  }

  // replacing an expression with side effects by its value would lose them
  if(has_subexpr(expr, ID_side_effect))
    return {};

  const auto value = numeric_cast<mp_integer>(
    simplify_expr(typecast_exprt{integer, integer_typet{}}, ns));
  if(!value.has_value())
    return {};

  return bid_decimal_floating_point_from_integer(*value, type);
}

constant_exprt decimal_floating_point_negate(const constant_exprt &constant)
{
  const std::size_t width = to_bv_type(constant.type()).get_width();
  const mp_integer bits = bvrep2integer(constant.get_value(), width, false);
  const mp_integer sign = power(2, width - 1);
  const mp_integer negated = bits >= sign ? bits - sign : bits + sign;
  return constant_exprt{integer2bvrep(negated, width), constant.type()};
}

std::string bid_decimal_floating_point_to_string(const constant_exprt &constant)
{
  const decimal_formatt format{to_bv_type(constant.type()).get_width()};
  const std::string width_suffix = std::to_string(format.width);
  const std::string suffix = format.width == 32   ? "DF"
                             : format.width == 64 ? "DD"
                                                  : "DL";

  mp_integer bits = bvrep2integer(constant.get_value(), format.width, false);
  const mp_integer sign = power(2, format.width - 1);
  const bool negative = bits >= sign;
  if(negative)
    bits -= sign;
  const std::string minus = negative ? "-" : "";

  // the five bits after the sign: 11111 NaN, 11110 infinity
  const mp_integer combination = bits >> (format.width - 6);
  if(combination == 0x1f)
    return minus + "__builtin_nand" + width_suffix + "(\"\")";
  if(combination == 0x1e)
    return minus + "__builtin_infd" + width_suffix + "()";

  mp_integer biased_exponent, coefficient;
  if((bits >> (format.width - 3)) == 3)
  {
    const std::size_t trailing_bits = format.coefficient_bits - 2;
    const mp_integer trailing_mask = power(2, trailing_bits);
    biased_exponent = (bits >> trailing_bits) % power(2, format.exponent_bits);
    coefficient = (mp_integer{4} << trailing_bits) + bits % trailing_mask;
  }
  else
  {
    const mp_integer coefficient_mask = power(2, format.coefficient_bits);
    biased_exponent = bits >> format.coefficient_bits;
    coefficient = bits % coefficient_mask;
  }

  // non-canonical coefficients denote zero (IEEE 754-2008 3.5.2)
  if(coefficient >= power(10, format.precision))
    coefficient = 0;

  return minus + integer2string(coefficient) + "E" +
         integer2string(biased_exponent - format.bias) + suffix;
}
