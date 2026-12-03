#include <assert.h>

int main()
{
  unsigned n;
  int x = 1 << n; // int << unsigned int, with n top

  int y = 0;
  if(n < 4)
    y = 1 << n;
  assert(y <= 16);

  int s;
  int r = 0;
  if(s >= -8 && s <= 8)
    r = s >> n; // shifts by at least the width yield 0 or -1
  assert(r >= -9);
  assert(r <= 9);

  int k;
  int z = 0;
  if(k >= 0 && k <= 31)
    z = 1 << k; // 1 << 31 wraps around to INT_MIN
  assert(z <= 1);
  assert(z != 8);

  return 0;
}
