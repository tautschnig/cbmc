// gsl's complex/test.c, built as test_c11 (with -DTEST_C11)
#include <assert.h>

#define TEST_C11
#include "cplx.h"

int main(void)
{
  gsl_complex z = gsl_complex_rect(3.0, 4.0);
  assert(GSL_REAL(z) == 3.0 && GSL_IMAG(z) == 4.0);
  assert(gsl_complex_abs2(z) == 25.0);
  gsl_complex c = gsl_complex_conjugate(z);
  assert(GSL_REAL(c) == 3.0 && GSL_IMAG(c) == -4.0);
  assert(GSL_IMAG(c) == 4.0);
  return 0;
}
