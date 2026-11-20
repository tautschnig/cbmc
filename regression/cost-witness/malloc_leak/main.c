// Memory allocated in a loop is never freed: the peak of the live bytes is
// linear in the number of iterations.
#include <stdlib.h>

unsigned nondet_unsigned(void);

int main()
{
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= N);
  for(unsigned i = 0; i < n; ++i)
  {
    int *p = malloc(4 * sizeof(int));
    if(p)
      p[0] = (int)i;
  }
  return 0;
}
