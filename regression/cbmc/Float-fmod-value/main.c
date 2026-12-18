#include <assert.h>
#include <math.h>

int main(void)
{
  double x, y;
  __CPROVER_assume(x == 0.5 && y == 8.0);
  assert(fmod(x, y) == 0.5);
  double a, b;
  __CPROVER_assume(a == 7.5 && b == 2.0);
  assert(fmod(a, b) == 1.5);
  return 0;
}
