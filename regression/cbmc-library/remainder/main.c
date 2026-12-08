#include <assert.h>
#include <math.h>

int main()
{
  double x = 3.0, y = 2.0;
  // 3 / 2 rounds to the even integer 2
  assert(remainder(x, y) == -1.0);
  assert(remainder(-x, y) == 1.0);
  return 0;
}
