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
  // races with main's release, which frees the lock while this thread
  // holds it
  if(MTX != 1)
    c = 0;
  __VERIFIER_atomic_release(&MTX);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thr, 0);
  // a call through a pointer that is no constant address: the function
  // itself runs, and writes MTX
  int *p = &MTX;
  __VERIFIER_atomic_release(p);
  return 0;
}
