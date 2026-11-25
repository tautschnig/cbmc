#include <assert.h>
#include <pthread.h>

void __VERIFIER_assume(int);

// a lock that the program implements itself, through a pointer parameter
// (as SV-COMP's 26_stack_cas)
int lock = 0;
int x = 0;

void __VERIFIER_atomic_acquire(int *m)
{
  __VERIFIER_assume(*m == 0);
  *m = 1;
}

void __VERIFIER_atomic_release(int *m)
{
  __VERIFIER_assume(*m == 1);
  *m = 0;
}

void *thr(void *arg)
{
  __VERIFIER_atomic_acquire(&lock);
  x = x + 1;
  assert(x == 1);
  x = x - 1;
  __VERIFIER_atomic_release(&lock);
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
