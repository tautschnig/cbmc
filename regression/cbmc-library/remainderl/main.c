#include <assert.h>
#include <math.h>

int main()
{
  long double x = 3.0l, y = 2.0l;
  // 3 / 2 rounds to the even integer 2
  assert(remainderl(x, y) == -1.0l);
  assert(remainderl(-x, y) == 1.0l);
  return 0;
}
