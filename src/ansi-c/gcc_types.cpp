/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

#include "gcc_types.h"

#include <util/c_types.h>
#include <util/config.h>
#include <util/decimal_float_bv.h>
#include <util/ieee_float.h>

floatbv_typet gcc_float16_type()
{
  floatbv_typet result=
    ieee_float_spect::half_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float16);
  return result;
}

floatbv_typet gcc_bf16_type()
{
  // bfloat16: the 8 exponent bits of binary32 and 7 fraction bits
  floatbv_typet result = ieee_float_spect{7, 8}.to_type();
  result.set(ID_C_c_type, ID_gcc_bf16);
  return result;
}

floatbv_typet gcc_float32_type()
{
  // not same as float!
  floatbv_typet result=
    ieee_float_spect::single_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float32);
  return result;
}

floatbv_typet gcc_float32x_type()
{
  // ISO/IEC TS 18661-3 requires _Float32x to have more precision than
  // _Float32; GCC uses binary64 (default_floatn_mode in gcc/targhooks.cc).
  // This is the format of double, but not the same type.
  floatbv_typet result = ieee_float_spect::double_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float32x);
  return result;
}

floatbv_typet gcc_float64_type()
{
  // not same as double!
  floatbv_typet result=
    ieee_float_spect::double_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float64);
  return result;
}

floatbv_typet gcc_float64x_type()
{
  // ISO/IEC TS 18661-3 requires _Float64x to have more precision than
  // _Float64. GCC (default_floatn_mode in gcc/targhooks.cc) uses the x87
  // extended format where there is one, and binary128 otherwise; this is the
  // format of long double where that is wider than double (x86, AArch64,
  // RISC-V, s390x). This is not the same type as long double.
  floatbv_typet result =
    config.ansi_c.long_double_width > config.ansi_c.double_width
      ? long_double_type()
      : ieee_float_spect::quadruple_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float64x);
  return result;
}

floatbv_typet gcc_float128_type()
{
  // not same as long double!
  floatbv_typet result=
    ieee_float_spect::quadruple_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float128);
  return result;
}

unsignedbv_typet gcc_unsigned_int128_type()
{
  unsignedbv_typet result(128);
  result.set(ID_C_c_type, ID_unsigned_int128);
  return result;
}

signedbv_typet gcc_signed_int128_type()
{
  signedbv_typet result(128);
  result.set(ID_C_c_type, ID_signed_int128);
  return result;
}

static bv_typet gcc_decimal_type(std::size_t width, const irep_idt &c_type)
{
  bv_typet result{width};
  result.set(ID_C_c_type, c_type);
  return result;
}

bv_typet gcc_decimal32_type()
{
  return gcc_decimal_type(32, ID_gcc_decimal32);
}

bv_typet gcc_decimal64_type()
{
  return gcc_decimal_type(64, ID_gcc_decimal64);
}

bv_typet gcc_decimal128_type()
{
  return gcc_decimal_type(128, ID_gcc_decimal128);
}

bool is_gcc_decimal_floating_point_type(const typet &type)
{
  return is_decimal_floating_point_type(type);
}
