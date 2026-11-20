#include <assert.h>
#include <pthread.h>

struct counter
{
  pthread_mutex_t m;
  int n;
  int hits;
} c = {PTHREAD_MUTEX_INITIALIZER, 0, 0};
pthread_mutex_t h = PTHREAD_MUTEX_INITIALIZER;

void *thr(void *arg)
{
  pthread_mutex_lock(&c.m);
  if(c.n < 100)
    c.n++;
  assert(c.n >= 0 && c.n <= 100);
  pthread_mutex_unlock(&c.m);
  pthread_mutex_lock(&h);
  if(c.hits < 5)
    c.hits++;
  assert(c.hits <= 5);
  pthread_mutex_unlock(&h);
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
