#include <assert.h>

int handler(int);

int main(void)
{
  // handler_strong.c's definition takes the place of the weak alias in
  // handler_default.c
  assert(handler(3) == 6);
  return 0;
}
