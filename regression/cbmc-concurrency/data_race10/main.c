#include <pthread.h>

int x;

void *thread(void *arg)
{
  x = 1;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  __CPROVER_atomic_begin();
  int y = x;
  __CPROVER_atomic_observe(1);
  __CPROVER_atomic_end();
  return y;
}
