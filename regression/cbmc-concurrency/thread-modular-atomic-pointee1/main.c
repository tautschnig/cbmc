#include <pthread.h>
#include <stdlib.h>

char *v;

void *set(void *arg)
{
  __CPROVER_atomic_begin();
  v[0] = 'X';
  __CPROVER_atomic_end();
  return 0;
}

void *reset(void *arg)
{
  // outside an atomic section: the atomic sections do not protect *v
  v[0] = 0;
  return 0;
}

int main()
{
  v = malloc(1);
  __CPROVER_assume(v != 0);
  pthread_t t1, t2;
  pthread_create(&t1, 0, set, 0);
  pthread_create(&t2, 0, reset, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  free(v);
  return 0;
}
