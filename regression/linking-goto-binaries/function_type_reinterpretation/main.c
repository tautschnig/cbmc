// gsl's library: gsl_complex is a struct of two doubles here
typedef struct
{
  double dat[2];
} gsl_complex;

// the external definition (gsl's complex/inline.c)
gsl_complex gsl_complex_rect(double x, double y)
{
  gsl_complex z;
  z.dat[0] = x;
  z.dat[1] = y;
  return z;
}

gsl_complex gsl_complex_conjugate(gsl_complex a)
{
  return gsl_complex_rect(a.dat[0], -a.dat[1]);
}

double gsl_complex_abs2(gsl_complex z)
{
  return z.dat[0] * z.dat[0] + z.dat[1] * z.dat[1];
}

void test_c11(void);

int main(void)
{
  test_c11();
  return 0;
}
