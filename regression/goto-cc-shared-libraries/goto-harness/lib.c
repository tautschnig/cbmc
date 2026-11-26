#include <assert.h>

unsigned lib_get(unsigned x)
{
  return x + 1;
}

unsigned lib_unused(unsigned x)
{
  unsigned y = x / 2;
  assert(y <= x);
  return y;
}
