#include <pthread.h>
#include <stdlib.h>

int *v;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void *set(void *arg)
{
  pthread_mutex_lock(&m);
  v[1] = 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  v = malloc(2 * sizeof(int));
  __CPROVER_assume(v != 0);
  pthread_t t1, t2;
  pthread_create(&t1, 0, set, 0);
  pthread_create(&t2, 0, set, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  free(v);
  return 0;
}
