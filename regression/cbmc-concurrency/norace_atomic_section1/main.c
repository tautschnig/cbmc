#include <pthread.h>

_Atomic int flag;

void *thread(void *arg)
{
  int *plain = (int *)&flag;
  // a plain lvalue in an atomic section: the section's accesses synchronise
  __CPROVER_atomic_begin();
  *plain = 2;
  __CPROVER_atomic_end();
  flag = 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
