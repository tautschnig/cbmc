#include <pthread.h>

_Bool nondet_bool(void);

int flag;

void wait_for_flag(void)
{
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "deadlock");
    // the atomic section is evaluated in the final state, too
    __CPROVER_atomic_begin();
    int observed = flag;
    __CPROVER_blocked_until(observed != 0);
    __CPROVER_atomic_end();
  }
  __CPROVER_assume(flag != 0);
}

void *setter(void *arg)
{
  flag = 1;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, setter, 0);
  wait_for_flag();
  return 0;
}
