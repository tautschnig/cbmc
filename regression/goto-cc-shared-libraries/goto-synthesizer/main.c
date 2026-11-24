#include <assert.h>

unsigned lib_twice(unsigned x);

int main(void)
{
  unsigned n = 3, i = 0;
  while(i < n)
    ++i;
  assert(lib_twice(n) == 6);
  return 0;
}
