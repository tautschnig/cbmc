#include <pthread.h>

int x;

void *thread(void *arg)
{
  __CPROVER_race_write(&x);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  __CPROVER_atomic_begin();
  int r = x;
  __CPROVER_atomic_end();
  return r;
}
