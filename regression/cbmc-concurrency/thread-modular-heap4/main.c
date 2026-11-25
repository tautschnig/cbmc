#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// A pool whose shutdown flag only main writes, as zstd's: the workers end
// once it is set, and main adds jobs only while it is not.
struct pool
{
  pthread_mutex_t m;
  int shutdown;
  int jobs;
};

void *worker(void *arg)
{
  struct pool *p = arg;
  for(;;)
  {
    pthread_mutex_lock(&p->m);
    if(p->shutdown)
    {
      pthread_mutex_unlock(&p->m);
      return 0;
    }
    if(p->jobs > 0)
      p->jobs--;
    pthread_mutex_unlock(&p->m);
  }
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
  pthread_mutex_lock(&p->m);
  int added = 0;
  if(!p->shutdown)
  {
    p->jobs++;
    added = 1;
  }
  pthread_mutex_unlock(&p->m);
  assert(added == 1);
  pthread_mutex_lock(&p->m);
  p->shutdown = 1;
  pthread_mutex_unlock(&p->m);
  pthread_mutex_lock(&p->m);
  assert(p->shutdown == 1);
  assert(p->shutdown == 0);
  pthread_mutex_unlock(&p->m);
  return 0;
}
