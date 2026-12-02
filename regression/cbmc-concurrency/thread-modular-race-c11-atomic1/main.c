#include <pthread.h>

_Atomic unsigned x;

void *thr(void *arg)
{
  // atomic accesses only: no data race
  unsigned r = x;
  x = r + 1;
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
