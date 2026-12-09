// C11 6.5.1.1(5), with the built-in functions instead of the library ones
#define cbrt(X)                                                                \
  _Generic(                                                                    \
    (X),                                                                       \
    long double: __builtin_cbrtl,                                              \
    default: __builtin_cbrt,                                                   \
    float: __builtin_cbrtf)(X)

double f(float x, double y, long double z)
{
  return cbrt(x) + cbrt(y) + cbrt(z) +
         (_Generic(x, float: _Generic(y, double: __builtin_fabs)))(y);
}

int main(void)
{
  return 0;
}
