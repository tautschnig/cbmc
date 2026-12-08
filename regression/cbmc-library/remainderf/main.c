#include <assert.h>
#include <math.h>

int main()
{
  float x = 3.0f, y = 2.0f;
  // 3 / 2 rounds to the even integer 2
  assert(remainderf(x, y) == -1.0f);
  assert(remainderf(-x, y) == 1.0f);
  return 0;
}
