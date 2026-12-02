#include <assert.h>

void f(void *p)
{
  unsigned char *c = p;
  if(c)
    assert(*c != 42);
}
