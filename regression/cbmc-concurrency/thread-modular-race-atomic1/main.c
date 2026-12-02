#include <pthread.h>
_Atomic int x;
int y;
void *w(void *arg)
{
  x = 1;
  __atomic_store_n(&y, 1, __ATOMIC_SEQ_CST);
  return 0;
}
void *r(void *arg)
{
  int a = x;          // atomic: no race with w's atomic write
  int b = y;          // plain read of y, which w writes atomically: a race
  return 0;
}
int main()
{
  pthread_t p, q;
  pthread_create(&p, 0, w, 0);
  pthread_create(&q, 0, r, 0);
  return 0;
}
