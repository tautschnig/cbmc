#include <assert.h>
#include <pthread.h>

unsigned v;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  unsigned old = v;
  v = old + 1;
  assert(v == old + 1);
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thr, 0);
  thr(0);
  return 0;
}
