/*******************************************************************\

Module: Decimal floating-point arithmetic on bit-vectors

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The decimal floating-point types _Decimal32, _Decimal64 and _Decimal128
/// (ISO/IEC TS 18661-2, C23) in the binary integer decimal (BID) encoding of
/// IEEE 754-2008 that GCC uses on x86 and AArch64, and the lowering of their
/// operations to bit-vector arithmetic.
///
/// Values of these types are bit-vectors (`bv`) of the width of the
/// interchange format, annotated with an `ID_C_c_type` of `gcc_decimal32`,
/// `gcc_decimal64` or `gcc_decimal128`, which hold the encoding. A typecast
/// from or to such a type is a reinterpretation of the bits, as for any `bv`.
/// The operations are:
/// - `ID_floatbv_plus`, `ID_floatbv_minus`, `ID_floatbv_mult` and
///   `ID_floatbv_div` (ieee_float_op_exprt) of decimal type;
/// - `ID_floatbv_typecast` (floatbv_typecast_exprt), a conversion of the
///   value, from or to a decimal type, from or to another decimal type, an
///   integer type, `bool`, `c_bool` or a binary floating-point type;
/// - `ID_ieee_float_equal`, `ID_ieee_float_notequal`, `ID_lt`, `ID_le`,
///   `ID_gt`, `ID_ge` with operands of decimal type;
/// - `ID_isnan`, `ID_isinf`, `ID_isfinite`, `ID_isnormal` with an operand of
///   decimal type.
///
/// The rounding mode operands use the numbering of ieee_floatt::rounding_modet,
/// which is also that of libgcc's decimal floating-point support
/// (`__dfp_set_round`): 0 to nearest, ties to even; 1 toward negative
/// infinity; 2 toward positive infinity; 3 toward zero; 4 to nearest, ties
/// away from zero. Any other value rounds to nearest, ties to even.
///
/// The results are those of IEEE 754-2008 and, where it leaves a choice, of
/// libgcc (GCC 15 and 16): a NaN result is the quieted first NaN operand
/// with its payload (or zero if the payload is not canonical), and the
/// default NaN of invalid operations is positive with payload zero.

#ifndef CPROVER_UTIL_DECIMAL_FLOAT_BV_H
#define CPROVER_UTIL_DECIMAL_FLOAT_BV_H

#include "expr.h"

class namespacet;

/// \return true if and only if \p type is one of the decimal floating-point
///   types: a `bv` of width 32, 64 or 128 annotated with the `ID_C_c_type`
///   `gcc_decimal32`, `gcc_decimal64` or `gcc_decimal128`
bool is_decimal_floating_point_type(const typet &type);

/// \return true if and only if \p type is a `bv` of width 32, 64 or 128.
///   Operations on decimal floating-point numbers (see the file comment) take
///   operands of such types as decimal floating-point numbers of that width,
///   also without the `ID_C_c_type` annotation, which is a comment and thus
///   may be lost when expressions that only differ in comments are merged
///   (e.g., by letify or hash-consing); no other operation of these
///   identifiers has `bv` operands or results.
bool is_decimal_floating_point_operand_type(const typet &type);

/// \return true if and only if \p expr is an operation on decimal
///   floating-point numbers that lower_decimal_floating_point() lowers (see
///   the file comment); its operands need not be lowered
bool is_decimal_floating_point_operation(const exprt &expr);

/// Lower an operation on decimal floating-point numbers to bit-vector
/// arithmetic.
/// \param expr: an expression for which
///   is_decimal_floating_point_operation() holds
/// \param ns: namespace
/// \return an expression of the same type as \p expr that does not contain
///   the operation, and that is a constant if all operands of \p expr are
///   constants
/// \throws unsupported_operation_exceptiont for conversions between
///   _Decimal128 and a binary floating-point type wider than 64 bits of an
///   operand that is not a constant, unless is_wide_decimal_conversion()
///   holds (see decimal_float_wide_conversion.h)
exprt lower_decimal_floating_point(const exprt &expr, const namespacet &ns);

#endif // CPROVER_UTIL_DECIMAL_FLOAT_BV_H
