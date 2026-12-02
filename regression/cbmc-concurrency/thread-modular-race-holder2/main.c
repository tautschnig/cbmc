#include <pthread.h>

int MTX;
unsigned c;

void __VERIFIER_atomic_acquire(void)
{
  __CPROVER_assume(MTX == 0);
  MTX = 1;
}

void __VERIFIER_atomic_release(void)
{
  __CPROVER_assume(MTX == 1);
  MTX = 0;
}

void *thr(void *arg)
{
  // a plain read of the lock without holding it: races with a release
  if(MTX == 0)
  {
    __VERIFIER_atomic_acquire();
    c = c + 1;
    __VERIFIER_atomic_release();
  }
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
