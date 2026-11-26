/*******************************************************************\

Module: Decimal floating-point constants

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Constants, conversions and arithmetic of the decimal floating-point types

#include "decimal_floating_point.h"

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/invariant.h>
#include <util/mathematical_types.h>
#include <util/namespace.h>
#include <util/simplify_expr.h>
#include <util/symbol_table_base.h>

#include "gcc_types.h"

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

irep_idt decimal_rounding_mode_identifier()
{
  return CPROVER_PREFIX "decimal_rounding_mode";
}

symbol_exprt decimal_rounding_mode_symbol()
{
  return symbol_exprt{decimal_rounding_mode_identifier(), signed_int_type()};
}

void add_decimal_rounding_mode_symbol(symbol_table_baset &symbol_table)
{
  const irep_idt &identifier = decimal_rounding_mode_identifier();
  if(symbol_table.has_symbol(identifier))
    return;

  // as libgcc's, the rounding mode is not thread-local, although C23 7.6
  // makes the floating-point environment thread-local
  symbolt symbol{identifier, signed_int_type(), ID_C};
  symbol.base_name = identifier;
  symbol.pretty_name = identifier;
  symbol.is_static_lifetime = true;
  symbol.is_lvalue = true;
  symbol.is_state_var = true;
  symbol.value = from_integer(0, signed_int_type());
  symbol.location.set_file("<built-in-additions>");
  symbol_table.add(symbol);
}

/// \return true if and only if \p type is an integer, Boolean or enumerated
///   type or a bit-field
static bool is_integral_type(const typet &type)
{
  const irep_idt &id = type.id();
  return id == ID_signedbv || id == ID_unsignedbv || id == ID_c_enum_tag ||
         id == ID_c_enum || id == ID_c_bit_field || id == ID_c_bool ||
         id == ID_bool;
}

std::optional<exprt> decimal_floating_point_typecast(
  const exprt &expr,
  const typet &dest_type,
  const namespacet &ns)
{
  const typet &src_type = expr.type();
  const bool src_is_decimal = is_gcc_decimal_floating_point_type(src_type);
  const bool dest_is_decimal = is_gcc_decimal_floating_point_type(dest_type);
  PRECONDITION(src_is_decimal || dest_is_decimal);

  // the lowering implements the BID encoding only
  if(!decimal_floating_point_encoding_is_bid())
    return {};

  if(src_is_decimal && dest_is_decimal)
  {
    if(src_type.get(ID_C_c_type) == dest_type.get(ID_C_c_type))
      return typecast_exprt::conditional_cast(expr, dest_type);
    return floatbv_typecast_exprt{
      expr, decimal_rounding_mode_symbol(), dest_type};
  }
  else if(dest_is_decimal)
  {
    if(is_integral_type(src_type))
    {
      auto constant = bid_decimal_floating_point_from_integer_constant(
        expr, to_bv_type(dest_type), ns);
      if(constant.has_value())
      {
        constant->type() = dest_type;
        return *constant;
      }
    }
    else if(src_type.id() != ID_floatbv)
      return {};

    return floatbv_typecast_exprt{
      expr, decimal_rounding_mode_symbol(), dest_type};
  }
  else
  {
    // C23 6.3.1.2: the result is 0 if the value compares equal to 0
    const exprt is_not_zero = ieee_float_notequal_exprt{
      expr, bid_decimal_floating_point_constant(0, 0, to_bv_type(src_type))};
    if(dest_type.id() == ID_bool)
      return is_not_zero;
    else if(dest_type.id() == ID_c_bool)
      return typecast_exprt{is_not_zero, dest_type};
    else if(is_integral_type(dest_type))
    {
      // the fractional part is discarded (C23 6.3.1.4)
      return floatbv_typecast_exprt{
        expr,
        from_integer(ieee_floatt::ROUND_TO_ZERO, signed_int_type()),
        dest_type};
    }
    else if(dest_type.id() == ID_floatbv)
    {
      // GCC (libgcc) rounds according to the decimal rounding mode
      if(to_floatbv_type(dest_type).get_width() < 32)
      {
        // libgcc converts to _Float16 via float, and then rounds according
        // to the binary rounding mode, which adjust_float_expressions adds
        const floatbv_typecast_exprt to_float{
          expr, decimal_rounding_mode_symbol(), float_type()};
        return typecast_exprt{to_float, dest_type};
      }
      return floatbv_typecast_exprt{
        expr, decimal_rounding_mode_symbol(), dest_type};
    }
    else
      return {};
  }
}

std::optional<typet>
decimal_floating_point_common_type(const typet &type0, const typet &type1)
{
  const bool decimal0 = is_gcc_decimal_floating_point_type(type0);
  const bool decimal1 = is_gcc_decimal_floating_point_type(type1);
  PRECONDITION(decimal0 || decimal1);

  typet result;
  if(decimal0 && decimal1)
  {
    result = to_bv_type(type0).get_width() >= to_bv_type(type1).get_width()
               ? type0
               : type1;
  }
  else if(decimal0 && is_integral_type(type1))
    result = type0;
  else if(decimal1 && is_integral_type(type0))
    result = type1;
  else
    return {};

  // the result is not an lvalue
  result.remove(ID_C_constant);
  result.remove(ID_C_volatile);
  result.remove(ID_C_restricted);
  return result;
}

std::optional<exprt> decimal_floating_point_arithmetic(
  const exprt &op0,
  const irep_idt &id,
  const exprt &op1,
  const namespacet &ns)
{
  PRECONDITION(
    id == ID_plus || id == ID_minus || id == ID_mult || id == ID_div);

  const auto type = decimal_floating_point_common_type(op0.type(), op1.type());
  if(!type.has_value())
    return {};

  auto convert = [&type, &ns](const exprt &op) -> std::optional<exprt>
  {
    if(
      op.type() == *type &&
      op.type().get(ID_C_c_type) == type->get(ID_C_c_type))
      return op;
    return decimal_floating_point_typecast(op, *type, ns);
  };
  const auto lhs = convert(op0);
  const auto rhs = convert(op1);
  if(!lhs.has_value() || !rhs.has_value())
    return {};

  const irep_idt floatbv_id = id == ID_plus    ? ID_floatbv_plus
                              : id == ID_minus ? ID_floatbv_minus
                              : id == ID_mult  ? ID_floatbv_mult
                                               : ID_floatbv_div;
  ieee_float_op_exprt result{
    *lhs, floatbv_id, *rhs, decimal_rounding_mode_symbol()};
  result.type() = *type;
  return std::move(result);
}
