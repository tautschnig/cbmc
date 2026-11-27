#include <pthread.h>
#include <stdlib.h>

char *v;

void *init(void *arg)
{
  v = malloc(1);
  return 0;
}

void *set(void *arg)
{
  __CPROVER_atomic_begin();
  v[0] = 'X';
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t0, t1, t2;
  // main allocates the object that v points to before it starts the threads
  // that write it (through a thread that main joins right away, a call), as
  // SV-COMP's pthread/singleton
  pthread_create(&t0, 0, init, 0);
  pthread_join(t0, 0);
  __CPROVER_assume(v != 0);
  pthread_create(&t1, 0, set, 0);
  pthread_create(&t2, 0, set, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  free(v);
  return 0;
}
