#include <pthread.h>

_Bool nondet_bool(void);

int flag;

void wait_for_flag(void)
{
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "deadlock");
    __CPROVER_blocked_until(flag != 0);
  }
  __CPROVER_assume(flag != 0);
}

void *setter(void *arg)
{
  // sets and resets the flag: the waiter may miss it
  flag = 1;
  flag = 0;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, setter, 0);
  wait_for_flag();
  return 0;
}
