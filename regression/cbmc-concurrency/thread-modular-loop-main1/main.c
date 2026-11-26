#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// A pool's shutdown flag, which only main writes (the worker reads it under
// the mutex): main keeps its value across its own loop that acquires the
// mutex, while the worker changes the jobs.
struct pool
{
  pthread_mutex_t m;
  int shutdown;
  int jobs;
};

void *worker(void *arg)
{
  struct pool *p = arg;
  pthread_mutex_lock(&p->m);
  if(!p->shutdown && p->jobs > 0)
    p->jobs--;
  pthread_mutex_unlock(&p->m);
  return 0;
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->m, 0);
  p->shutdown = 0;
  p->jobs = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, p);
  for(int i = 0; i < 2; i++)
  {
    pthread_mutex_lock(&p->m);
    if(p->jobs < 10)
      p->jobs++;
    pthread_mutex_unlock(&p->m);
  }
  pthread_mutex_lock(&p->m);
  assert(p->shutdown == 0);
  p->shutdown = 1;
  pthread_mutex_unlock(&p->m);
  return 0;
}
