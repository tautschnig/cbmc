#include <stdlib.h>
#include <string.h>

unsigned nondet_unsigned(void);

int main()
{
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= 4);

  char *buf = malloc(n + 1);
  if(!buf)
    return 0;
  for(unsigned i = 0; i < n; ++i)
    buf[i] = 'a';
  buf[n] = 0;

  char copy[5];
  memcpy(copy, buf, n + 1);
  memset(buf, 'b', n);
  char *found = strstr(copy, "aa");
  (void)found;

  int *zeros = calloc(n, sizeof(int));
  char *bigger = realloc(buf, 2 * n + 2);
  if(bigger)
    buf = bigger;
  free(zeros);
  free(buf);

  return 0;
}
