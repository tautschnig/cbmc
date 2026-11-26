/*******************************************************************\

Module: Conversions between _Decimal128 and wide binary floating-point
        formats

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Conversions between _Decimal128 (BID encoding) and binary floating-point
/// formats with 15 exponent bits: IEEE 754 binary128 (`long double` on
/// AArch64 and, in CBMC, on x86_64; `_Float128`), x87 extended precision
/// (`ieee_float_spect::x86_80()`, with its explicit integer bit), and the
/// 96-bit `long double` that CBMC uses for i386 (`ieee_float_spect(80, 15)`).
///
/// The conversions are correctly rounded in the five decimal rounding modes
/// (libgcc rounds conversions in both directions by the decimal rounding
/// mode). They scale the significand by a power of ten from a two-level
/// table of truncated powers of ten, 10^(64 i + j) ~ A[i] * 5^j * 2^j / 2^s
/// with 248-bit entries A[i] and exact 5^j, and decide exactness (exact
/// results, ties) from the fraction bits of the product. The number of bits
/// is the one that the exact worst-case analysis of
/// scripts/decimal_float_worst_cases.py proves sufficient.
///
/// The results follow libgcc's conventions: an exact decimal result has the
/// exponent closest to 0 and an inexact one 34 digits; NaNs keep their sign
/// and the most significant bits of the payload, quieted (a decimal payload
/// that would not be canonical becomes 0); binary results are subnormal or
/// overflow to infinity or the largest finite number as IEEE 754 prescribes.

#ifndef CPROVER_UTIL_DECIMAL_FLOAT_WIDE_CONVERSION_H
#define CPROVER_UTIL_DECIMAL_FLOAT_WIDE_CONVERSION_H

#include "expr.h"

class floatbv_typet;
class ieee_float_spect;
class namespacet;

/// A decoded decimal rounding mode: exactly one of the Boolean expressions
/// holds (rounding to nearest with ties to even, to nearest with ties away
/// from zero, toward positive infinity, toward negative infinity, toward
/// zero).
struct decimal_rounding_mode_bitst
{
  exprt to_even, to_away, upward, downward, toward_zero;
};

/// \return true if and only if conversions between the decimal format of
///   \p decimal_width bits and the binary format \p binary are implemented
///   by wide_binary_to_decimal() and wide_decimal_to_binary(): the decimal
///   format is _Decimal128 and the binary one has 15 exponent bits and a
///   precision for which the worst-case analysis was done (64, 81 or 113
///   bits)
bool is_wide_decimal_conversion(
  const ieee_float_spect &binary,
  std::size_t decimal_width);

/// Convert \p src, a binary floating-point number, to \p dest_type, the
/// _Decimal128 type (a `bv` of 128 bits), correctly rounded according to
/// \p rm.
/// \param src: an expression of a binary floating-point type for which
///   is_wide_decimal_conversion() holds
/// \param dest_type: the decimal type
/// \param rm: the decoded decimal rounding mode
/// \param ns: namespace
/// \return an expression of type \p dest_type
exprt wide_binary_to_decimal(
  const exprt &src,
  const typet &dest_type,
  const decimal_rounding_mode_bitst &rm,
  const namespacet &ns);

/// Convert \p src, a _Decimal128 number (a `bv` of 128 bits holding the BID
/// encoding), to the binary floating-point type \p dest_type, correctly
/// rounded according to \p rm.
/// \param src: the decimal operand
/// \param dest_type: a binary floating-point type for which
///   is_wide_decimal_conversion() holds
/// \param rm: the decoded decimal rounding mode
/// \param ns: namespace
/// \return an expression of type \p dest_type
exprt wide_decimal_to_binary(
  const exprt &src,
  const floatbv_typet &dest_type,
  const decimal_rounding_mode_bitst &rm,
  const namespacet &ns);

#endif // CPROVER_UTIL_DECIMAL_FLOAT_WIDE_CONVERSION_H
