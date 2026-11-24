#include <assert.h>

char foo[8];

char *last(char *p)
{
  assert(p[7] == 0);
  return p + 7;
}
