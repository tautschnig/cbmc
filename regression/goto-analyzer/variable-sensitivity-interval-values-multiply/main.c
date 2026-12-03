#include <assert.h>

int nondet_int(void);

int main()
{
  int k;
  int z = 0;
  if(k >= 1 && k <= 1073741824)
    z = k * 4; // 1073741824 * 4 wraps around to 0
  assert(z <= 4);

  unsigned u = nondet_int() ? 2 : 3;
  unsigned w = u * 5;
  assert(w >= 10);
  assert(w <= 15);

  return 0;
}
