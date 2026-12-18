#include <assert.h>
#include <math.h>

int main(void)
{
  double a, b;
  __CPROVER_assume(a == 7.5 && b == 2.0);
  assert(remainder(a, b) != -0.5);
  return 0;
}
