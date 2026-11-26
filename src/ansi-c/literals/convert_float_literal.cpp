/*******************************************************************\

Module: C++ Language Conversion

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// C++ Language Conversion

#include "convert_float_literal.h"

#include <util/c_types.h>
#include <util/config.h>
#include <util/exception_utils.h>
#include <util/ieee_float.h>
#include <util/std_expr.h>

#include <ansi-c/decimal_floating_point.h>
#include <ansi-c/gcc_types.h>

#include "parse_float.h"

/// Build a constant of a decimal floating-point type from a literal with
/// suffix DF, DD or DL (ISO/IEC TS 18661-2, C23 6.4.4.2).
static constant_exprt convert_decimal_float_literal(
  const parse_floatt &parsed_float,
  const source_locationt &source_location)
{
  if(parsed_float.exponent_base != 10)
  {
    throw invalid_source_file_exceptiont{
      "hexadecimal floating constants cannot have a decimal suffix",
      source_location};
  }

  if(!decimal_floating_point_encoding_is_bid())
  {
    throw invalid_source_file_exceptiont{
      "decimal floating constants are not supported for " +
        id2string(config.ansi_c.arch) + ", which uses the DPD encoding",
      source_location};
  }

  const bv_typet type = parsed_float.is_float  ? gcc_decimal32_type()
                        : parsed_float.is_long ? gcc_decimal128_type()
                                               : gcc_decimal64_type();
  constant_exprt result = bid_decimal_floating_point_constant(
    parsed_float.significand, parsed_float.exponent, type);
  result.add_source_location() = source_location;
  return result;
}

/// build an expression from a floating-point literal
/// \return either a constant_exprt or a complex_exprt
exprt convert_float_literal(
  const std::string &src,
  const source_locationt &source_location)
{
  parse_floatt parsed_float(src);

  if(parsed_float.is_decimal)
    return convert_decimal_float_literal(parsed_float, source_location);

  // In ANSI-C, float literals are double by default,
  // unless marked with 'f' (this can be overridden with
  // config.ansi_c.single_precision_constant).
  // Furthermore, floating-point literals can be complex.

  floatbv_typet type;

  if(parsed_float.is_float)
    type = float_type();
  else if(parsed_float.is_long)
    type = long_double_type();
  else if(parsed_float.is_float16)
    type = gcc_float16_type();
  else if(parsed_float.is_float32)
    type = gcc_float32_type();
  else if(parsed_float.is_float32x)
    type = gcc_float32x_type();
  else if(parsed_float.is_float64)
    type = gcc_float64_type();
  else if(parsed_float.is_float64x)
    type = gcc_float64x_type();
  else if(parsed_float.is_float80)
  {
    type = ieee_float_spect(64, 15).to_type();
    type.set(ID_C_c_type, ID_long_double);
  }
  else if(parsed_float.is_float128)
    type = gcc_float128_type();
  else if(parsed_float.is_float128x)
    type = gcc_float128x_type();
  else
  {
    // default
    if(config.ansi_c.single_precision_constant)
      type = float_type(); // default
    else
      type = double_type(); // default
  }

  // This may require rounding.
  auto rm = ieee_floatt::rounding_modet::ROUND_TO_EVEN;
  ieee_floatt a(type, rm);

  if(parsed_float.exponent_base==10)
    a.from_base10(parsed_float.significand, parsed_float.exponent);
  else if(parsed_float.exponent_base==2) // hex
    a.build(parsed_float.significand, parsed_float.exponent);
  else
    UNREACHABLE;

  constant_exprt result = a.to_expr();
  // ieee_floatt::to_expr gives us the representation, but doesn't preserve the
  // distinction between bitwise-identical types such as _Float32 vs. float,
  // so ensure we preserve that here:
  result.type() = type;

  if(parsed_float.is_imaginary)
  {
    const complex_typet complex_type(type);

    constant_exprt zero_real_component = ieee_floatt::zero(type).to_expr();
    // As above, ensure we preserve the exact type of the literal:
    zero_real_component.type() = type;

    complex_exprt complex{zero_real_component, result, complex_type};
    complex.add_source_location() = source_location;
    return std::move(complex);
  }

  result.add_source_location() = source_location;
  return std::move(result);
}
