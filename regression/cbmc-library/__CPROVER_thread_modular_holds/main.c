#include <assert.h>
#include <pthread.h>

void __VERIFIER_assume(int);

// a lock that the program implements itself
int lock = 0;
int x = 0;

void __VERIFIER_atomic_acquire()
{
  __VERIFIER_assume(lock == 0);
  lock = 1;
}

void __VERIFIER_atomic_release()
{
  __VERIFIER_assume(lock == 1);
  lock = 0;
}

void *thr(void *arg)
{
  __VERIFIER_atomic_acquire();
  // while the thread holds the lock, lock stays 1
  // (__CPROVER_thread_modular_holds in the havoc of lock)
  assert(lock == 1);
  x = 1;
  __VERIFIER_atomic_release();
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
