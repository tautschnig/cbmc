#include <pthread.h>

_Bool nondet_bool(void);

// 0: free, 1: held
int m1, m2;

void lock(int *m)
{
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "deadlock");
    __CPROVER_blocked_until(*m == 0);
  }
  __CPROVER_atomic_begin();
  __CPROVER_assume(*m == 0);
  *m = 1;
  __CPROVER_atomic_end();
}

void *thread(void *arg)
{
  lock(&m2);
  lock(&m1);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  lock(&m1);
  lock(&m2);
  return 0;
}
