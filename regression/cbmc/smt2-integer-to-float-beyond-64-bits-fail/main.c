#include <assert.h>

int main(void)
{
  __CPROVER_integer i;
  __CPROVER_assume(i == (__CPROVER_integer)1099511627776 * 1073741824);
  double d = (double)i;
  assert(d != 0x1p70);
  return 0;
}
