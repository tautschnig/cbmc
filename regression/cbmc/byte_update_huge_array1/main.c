#include <stdlib.h>
#include <string.h>

int main()
{
  unsigned long size;
  __CPROVER_assume(size > 0x8000000000000000ul);
  unsigned char *a = malloc(size);
  unsigned char *b = malloc(size);
  memcpy(b, a, size);
  __CPROVER_assert(a[0] == b[0], "copied");
  __CPROVER_assert(a[size - 1] == b[size - 1], "last copied");
}
