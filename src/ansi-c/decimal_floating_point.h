/*******************************************************************\

Module: Decimal floating-point constants

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Constants, conversions and arithmetic of the decimal floating-point types
/// _Decimal32, _Decimal64 and _Decimal128 (ISO/IEC TS 18661-2, C23), encoded
/// in the binary integer decimal (BID) interchange formats of IEEE 754-2008
/// that GCC uses on x86 and AArch64. The operations are expressions that
/// util/decimal_float_bv.h describes and lowers.

#ifndef CPROVER_ANSI_C_DECIMAL_FLOATING_POINT_H
#define CPROVER_ANSI_C_DECIMAL_FLOATING_POINT_H

#include <util/mp_arith.h>
#include <util/std_expr.h>

#include <optional>
#include <string>

class bv_typet;
class namespacet;
class symbol_table_baset;

/// Convert the decimal number \p coefficient * 10^\p exponent to the BID
/// encoding of \p type, rounding to nearest, ties to even, as IEEE 754-2008
/// requires for the conversion of decimal character sequences: the result
/// keeps the exponent (the quantum) of the input where it can, overflow gives
/// infinity, and underflow gives a subnormal number or zero.
/// \param coefficient: non-negative integer coefficient
/// \param exponent: exponent of 10
/// \param type: a decimal floating-point type (gcc_decimal32_type() etc.)
/// \return a constant of type \p type
constant_exprt bid_decimal_floating_point_constant(
  const mp_integer &coefficient,
  const mp_integer &exponent,
  const bv_typet &type);

/// \return true if and only if GCC uses the BID encoding of decimal
///   floating-point numbers for the configured architecture; it uses the
///   densely packed decimal (DPD) encoding on POWER and System z
bool decimal_floating_point_encoding_is_bid();

/// Convert the integer \p value to \p type, as C converts an integer to a
/// decimal floating-point type (IEEE 754-2008 convertFromInt: exponent 0,
/// rounded to nearest, ties to even, if the precision does not suffice).
/// \param value: the integer
/// \param type: a decimal floating-point type
/// \return a constant of type \p type
constant_exprt bid_decimal_floating_point_from_integer(
  const mp_integer &value,
  const bv_typet &type);

/// Convert \p expr, an expression of integer type, to \p type, a decimal
/// floating-point type, if \p expr has no side effects and simplifies to a
/// constant, and the encoding is BID.
/// \return the converted constant, or an empty optional otherwise
std::optional<constant_exprt> bid_decimal_floating_point_from_integer_constant(
  const exprt &expr,
  const bv_typet &type,
  const namespacet &ns);

/// Negate a decimal floating-point constant, which flips its sign bit
/// (IEEE 754-2008 5.5.1, for any encoding, NaNs included).
/// \param constant: a constant of a decimal floating-point type
/// \return \p constant with its sign bit flipped
constant_exprt decimal_floating_point_negate(const constant_exprt &constant);

/// Print a BID-encoded decimal floating-point constant as a C expression:
/// `<coefficient>E<exponent>` with suffix DF, DD or DL for finite numbers,
/// GCC's `__builtin_infd64()` and `__builtin_nand64("")` (and their 32- and
/// 128-bit versions) for infinities and NaNs, preceded by `-` if the sign
/// bit is set.
/// \param constant: a constant of a decimal floating-point type
/// \return a C expression denoting \p constant
std::string
bid_decimal_floating_point_to_string(const constant_exprt &constant);

/// \return the identifier of the variable that holds the decimal rounding
///   mode, `__CPROVER_decimal_rounding_mode`, which uses the numbering of
///   ieee_floatt::rounding_modet (as libgcc's `__dfp_set_round` does)
irep_idt decimal_rounding_mode_identifier();

/// \return the variable that holds the decimal rounding mode
symbol_exprt decimal_rounding_mode_symbol();

/// Add the variable that holds the decimal rounding mode to \p symbol_table,
/// unless it is there already. The C front-end adds it to translation units
/// that use decimal floating-point types only (rather than declaring it in
/// all of them, as it does `__CPROVER_rounding_mode`): it is a global
/// variable that is initialised to 0, rounding to nearest, ties to even.
void add_decimal_rounding_mode_symbol(symbol_table_baset &symbol_table);

/// Convert \p expr to \p dest_type, as C converts values (C23 6.3.1.4,
/// 6.3.1.5 and 6.3.1.2 for `_Bool`), where the type of \p expr or
/// \p dest_type (or both) is a decimal floating-point type and the other one
/// is a decimal floating-point type, an integer, Boolean or enumerated type,
/// a bit-field or a binary floating-point type. Integer constants are
/// converted to constants.
/// \return the conversion, or an empty optional if the types cannot be
///   converted
std::optional<exprt> decimal_floating_point_typecast(
  const exprt &expr,
  const typet &dest_type,
  const namespacet &ns);

/// The usual arithmetic conversions (C23 6.3.1.8) when \p type0 or \p type1
/// is a decimal floating-point type: the other one must be a decimal
/// floating-point type (the result is the wider one) or an integer, Boolean or
/// enumerated type, or a bit-field (the result is the decimal type).
/// \return the common type, or an empty optional if there is none
std::optional<typet>
decimal_floating_point_common_type(const typet &type0, const typet &type1);

/// \return \p op0 \p id \p op1, where \p id is ID_plus, ID_minus, ID_mult
///   or ID_div, after converting \p op0 and \p op1 to their common type
///   (decimal_floating_point_common_type()), or an empty optional if they do
///   not have one; the operation rounds according to the decimal rounding mode
std::optional<exprt> decimal_floating_point_arithmetic(
  const exprt &op0,
  const irep_idt &id,
  const exprt &op1,
  const namespacet &ns);

#endif // CPROVER_ANSI_C_DECIMAL_FLOATING_POINT_H
