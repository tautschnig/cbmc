#include <assert.h>

double _Complex make(double re, double _Complex im)
{
  double _Complex z;
  __real__ z = re;
  __imag__ z = __real__ im;
  return z;
}

int main(void)
{
  double _Complex w = make(1.0, 2.0);
  assert(__real__ w == 1.0);
  assert(__imag__ w == 2.0);
  assert(__imag__ w == 1.0);
  return 0;
}
