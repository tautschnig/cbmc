/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

#include "gcc_types.h"

#include <util/ieee_float.h>

floatbv_typet gcc_float16_type()
{
  floatbv_typet result=
    ieee_float_spect::half_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float16);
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
  // not same as float!
  floatbv_typet result=
    ieee_float_spect::single_precision().to_type();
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
  // not same as double!
  floatbv_typet result=
    ieee_float_spect::double_precision().to_type();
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

floatbv_typet gcc_float128x_type()
{
  // not same as long double!
  floatbv_typet result=
    ieee_float_spect::quadruple_precision().to_type();
  result.set(ID_C_c_type, ID_gcc_float128x);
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
  if(type.id() != ID_bv)
    return false;

  const irep_idt &c_type = type.get(ID_C_c_type);
  return c_type == ID_gcc_decimal32 || c_type == ID_gcc_decimal64 ||
         c_type == ID_gcc_decimal128;
}
