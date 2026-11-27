// Appending to a string with strcat takes time linear in the length of the
// string, so n appends take quadratic time.
#include <string.h>

unsigned nondet_unsigned(void);

int main()
{
  char buf[N + 1];
  buf[0] = 0;
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= N);
  for(unsigned i = 0; i < n; ++i)
    strcat(buf, "x");
  return buf[0];
}
