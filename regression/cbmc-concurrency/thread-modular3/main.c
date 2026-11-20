#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
unsigned a, b;

_Bool equal(void)
{
  return a == b;
}

void *both(void *arg)
{
  pthread_mutex_lock(&m);
  a++;
  b++;
  pthread_mutex_unlock(&m);
  return 0;
}

void *check(void *arg)
{
  pthread_mutex_lock(&m);
  if(a != 0)
    assert(b == 0); // fails: b == a
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  __CPROVER_lock_invariant(&m, equal, &a, sizeof(a));
  __CPROVER_lock_invariant(&m, equal, &b, sizeof(b));
  pthread_t t1, t2;
  pthread_create(&t1, 0, both, 0);
  pthread_create(&t2, 0, check, 0);
  return 0;
}
