#include <assert.h>
#include <pthread.h>

int x;
int *p;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void *inc(void *arg)
{
  pthread_mutex_lock(&m);
  if(*p < 10)
    *p = *p + 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  // before the threads start: they see p's value
  p = &x;
  pthread_t t1, t2;
  pthread_create(&t1, 0, inc, 0);
  pthread_create(&t2, 0, inc, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  assert(x <= 10);
  return 0;
}
