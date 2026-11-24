/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

#ifndef CPROVER_ANSI_C_GCC_TYPES_H
#define CPROVER_ANSI_C_GCC_TYPES_H

#include <util/bitvector_types.h>

// These are gcc-specific; most are not implemented by clang
// https://gcc.gnu.org/onlinedocs/gcc/Floating-Types.html

floatbv_typet gcc_float16_type();
floatbv_typet gcc_float32_type();
floatbv_typet gcc_float32x_type();
floatbv_typet gcc_float64_type();
floatbv_typet gcc_float64x_type();
floatbv_typet gcc_float128_type();
floatbv_typet gcc_float128x_type();
unsignedbv_typet gcc_unsigned_int128_type();
signedbv_typet gcc_signed_int128_type();

// The decimal floating-point types of ISO/IEC TS 18661-2 and C23, GCC's
// _Decimal32, _Decimal64 and _Decimal128
// (https://gcc.gnu.org/onlinedocs/gcc/Decimal-Float.html). CBMC does not
// model their arithmetic: values of these types are bit-vectors of the width
// of the interchange format, holding its encoding.
bv_typet gcc_decimal32_type();
bv_typet gcc_decimal64_type();
bv_typet gcc_decimal128_type();

/// \return true if and only if \p type is one of the decimal floating-point
///   types returned by gcc_decimal32_type(), gcc_decimal64_type() and
///   gcc_decimal128_type()
bool is_gcc_decimal_floating_point_type(const typet &type);

#endif // CPROVER_ANSI_C_GCC_TYPES_H
