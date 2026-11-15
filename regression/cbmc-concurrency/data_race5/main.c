#include <pthread.h>

int x, flag, counter;

void *thread(void *arg)
{
  x = 1;
  // a plain flag does not synchronise
  flag = 1;
  __CPROVER_atomic_begin();
  ++counter;
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  __CPROVER_atomic_begin();
  ++counter;
  __CPROVER_atomic_end();
  if(flag)
    return x;
  return 0;
}
