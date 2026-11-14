#include <pthread.h>

_Bool nondet_bool(void);

int flag;

void *spinner(void *arg)
{
  // neither terminates nor blocks
  int i = 0;
  while(1)
    ++i;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, spinner, 0);
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "deadlock");
    __CPROVER_blocked_until(flag != 0);
  }
  __CPROVER_assume(flag != 0);
  return 0;
}
