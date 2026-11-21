#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

char *v;

void *init(void *arg)
{
  v = malloc(8);
  return 0;
}

void *set(void *arg)
{
  if(v)
    v[0] = 'B';
  return (void *)1;
}

int main()
{
  pthread_t t1, t2;
  void *result;
  // each thread runs alone while main waits for it: calls
  pthread_create(&t1, 0, init, 0);
  pthread_join(t1, 0);
  pthread_create(&t2, 0, set, 0);
  pthread_join(t2, &result);
  assert(!v || v[0] == 'B');
  assert(result == (void *)1);
  return 0;
}
