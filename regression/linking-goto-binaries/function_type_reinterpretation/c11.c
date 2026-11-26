// gsl's complex/test.c, built as test_c11: gsl_complex is double _Complex
#include <assert.h>

typedef double _Complex gsl_complex;

gsl_complex gsl_complex_conjugate(gsl_complex a);
double gsl_complex_abs2(gsl_complex z);

inline gsl_complex gsl_complex_rect(double x, double y)
{
  gsl_complex z;
  __real__ z = x;
  __imag__ z = y;
  return z;
}

void test_c11(void)
{
  gsl_complex z = gsl_complex_rect(3.0, 4.0);
  assert(__real__ z == 3.0 && __imag__ z == 4.0);
  assert(gsl_complex_abs2(z) == 25.0);
  gsl_complex c = gsl_complex_conjugate(z);
  assert(__real__ c == 3.0 && __imag__ c == -4.0);
  assert(__imag__ c == 4.0);
}
