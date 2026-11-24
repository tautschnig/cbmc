// gsl's gsl_complex.h and gsl_complex_math.h: with <complex.h> and C11,
// gsl_complex is double _Complex, and otherwise a struct with the same
// representation (C11 6.2.5p13).
#ifdef TEST_C11
typedef double _Complex gsl_complex;
#  define GSL_REAL(z) (((double *)&(z))[0])
#  define GSL_IMAG(z) (((double *)&(z))[1])
#else
typedef struct
{
  double dat[2];
} gsl_complex;
#  define GSL_REAL(z) ((z).dat[0])
#  define GSL_IMAG(z) ((z).dat[1])
#endif

#ifndef INLINE_FUN
#  define INLINE_FUN inline
#endif

gsl_complex gsl_complex_conjugate(gsl_complex a);
double gsl_complex_abs2(gsl_complex z);

INLINE_FUN gsl_complex gsl_complex_rect(double x, double y)
{
  gsl_complex z;
  GSL_REAL(z) = x;
  GSL_IMAG(z) = y;
  return z;
}
