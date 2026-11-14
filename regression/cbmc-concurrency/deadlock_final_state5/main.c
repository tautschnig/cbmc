#include <pthread.h>

_Bool nondet_bool(void);

// 0: free, 1: held
int m1, m2;

void lock(int *m)
{
  if(nondet_bool())
  {
    // stop here, blocked unless the lock is free in the final state
    __CPROVER_assert(!__CPROVER_deadlocked(), "deadlock");
    __CPROVER_blocked_until(*m == 0);
  }
  __CPROVER_atomic_begin();
  __CPROVER_assume(*m == 0);
  *m = 1;
  __CPROVER_atomic_end();
}

void unlock(int *m)
{
  *m = 0;
}

void *thread(void *arg)
{
  // the opposite order of main: a deadlock
  lock(&m2);
  lock(&m1);
  unlock(&m1);
  unlock(&m2);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  lock(&m1);
  lock(&m2);
  unlock(&m2);
  unlock(&m1);
  return 0;
}
