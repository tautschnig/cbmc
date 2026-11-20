#include <assert.h>
#include <pthread.h>

int s;

void *set(void *arg)
{
  int l = 4;
  __CPROVER_atomic_begin();
  s = l;
  __CPROVER_atomic_end();
  __CPROVER_atomic_begin();
  // others write s too, but only ever 4
  assert(s == l);
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, set, 0);
  pthread_create(&t2, 0, set, 0);
  return 0;
}
