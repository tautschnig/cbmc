#include <assert.h>
#include <math.h>

int main(void)
{
  double x, y;
  __CPROVER_assume(x == 0.5 && y == 8.0);
  assert(fmod(x, y) != 0.5);
  return 0;
}
