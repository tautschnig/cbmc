#include <assert.h>
#include <math.h>

int main(void)
{
  double x;
  __CPROVER_assume(x > 1.0 && x < 2.0);
  assert(floor(x) == 1.0);
  assert(ceil(x) == 2.0);
  return 0;
}
