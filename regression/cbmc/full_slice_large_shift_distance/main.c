#include <assert.h>

int main(void)
{
  unsigned long long x, y;
  if(y == 0)
    x = y >> 0x100000000ULL;
  else
    x = 1;
  assert(x != 2);
  return 0;
}
