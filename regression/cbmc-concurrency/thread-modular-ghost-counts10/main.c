#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t d = PTHREAD_MUTEX_INITIALIZER;
int started;
int finished;

void *worker(void *arg)
{
  pthread_mutex_lock(&m);
  started = started + 1;
  pthread_mutex_unlock(&m);
  pthread_mutex_lock(&d);
  finished = finished + 1;
  pthread_mutex_unlock(&d);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, worker, 0);
  pthread_create(&t, 0, worker, 0);
  pthread_mutex_lock(&d);
  int f = finished;
  pthread_mutex_unlock(&d);
  if(f >= 1)
  {
    pthread_mutex_lock(&m);
    assert(started >= 1);
    assert(started >= 2);
    pthread_mutex_unlock(&m);
  }
  return 0;
}
