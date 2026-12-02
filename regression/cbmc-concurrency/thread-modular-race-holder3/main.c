#include <pthread.h>

int MTX;
unsigned c;

void __VERIFIER_atomic_acquire(int *m)
{
  __CPROVER_assume(*m == 0);
  *m = 1;
}

void __VERIFIER_atomic_release(int *m)
{
  __CPROVER_assume(*m == 1);
  *m = 0;
}

void *thr(void *arg)
{
  __VERIFIER_atomic_acquire(&MTX);
  // a plain read of the lock by its holder: no other thread writes it
  if(MTX != 1)
    c = 0;
  c = c + 1;
  __VERIFIER_atomic_release(&MTX);
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
