// A pointer rebuilt by a 64-bit integer store through a cast lvalue keeps
// its old target {y}; it really points to x. Racy: thread writes x, main
// writes x.
#include <pthread.h>
#include <stdint.h>
int x, y;
int *q = &y;
uintptr_t launder(uintptr_t a)
{
  uintptr_t b = 0;
  for(int k = 0; k < 64; k++)
    if((a >> k) & 1)
      b |= (uintptr_t)1 << k;
  return b;
}
void *t(void *arg)
{
  *q = 1;
  return 0;
}
int main()
{
  *(uintptr_t *)&q = launder((uintptr_t)&x);
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  x = 2;
  pthread_join(h, 0);
  return 0;
}
