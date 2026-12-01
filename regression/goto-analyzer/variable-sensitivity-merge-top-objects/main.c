#include <assert.h>

int x;

int main(void)
{
  // With pointers abstracted as top or bottom (the default), writing through
  // p sets all objects to top.
  int *p = &x;
  int c;

  x = 1;
  if(c)
    *p = 5;
  assert(x == 1);

  x = 1;
  if(c)
  {
  }
  else
    *p = 5;
  assert(x == 1);

  return 0;
}
