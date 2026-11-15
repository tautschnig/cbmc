#include <pthread.h>

_Bool nondet_bool(void);

int m;

void lock(int *m)
{
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "deadlock");
    __CPROVER_blocked_until(*m == 0);
  }
  __CPROVER_assume(*m == 0);
  *m = 1;
}

void *thread(void *arg)
{
  __CPROVER_assert(m == 1, "spawned after the lock was taken");
  return 0;
}

int main()
{
  // before any thread is spawned
  lock(&m);
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  return 0;
}
