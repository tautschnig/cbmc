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
  __VERIFIER_atomic_acquire();
  // a plain read of the lock by its holder: no other thread writes it
  if(MTX != 1)
    c = 0;
  c = c + 1;
  __VERIFIER_atomic_release();
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
