#include <stdlib.h>

unsigned nondet_unsigned(void);

int main()
{
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= 4);
  for(unsigned i = 0; i < n; ++i)
  {
    char *p = malloc(8);
    if(i % 2)
      free(p);
  }
  return 0;
}
