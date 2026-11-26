// gsl's complex/math.c: an inline definition of gsl_complex_rect
#include "cplx.h"

gsl_complex gsl_complex_conjugate(gsl_complex a)
{
  return gsl_complex_rect(GSL_REAL(a), -GSL_IMAG(a));
}

double gsl_complex_abs2(gsl_complex z)
{
  return GSL_REAL(z) * GSL_REAL(z) + GSL_IMAG(z) * GSL_IMAG(z);
}
