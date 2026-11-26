#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// As mbrossard/threadpool: workers take jobs from a pool until a graceful
// shutdown finds the queue empty; destroy joins them in a loop, after which
// main reads the count of the jobs done without a lock.
struct pool
{
  pthread_mutex_t m;
  pthread_cond_t c;
  int count;
  int shutdown;
  int exited;
  pthread_t threads[2];
};

pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER;
int done;

void *worker(void *arg)
{
  struct pool *p = arg;
  for(;;)
  {
    pthread_mutex_lock(&p->m);
    while(p->count == 0 && !p->shutdown)
      pthread_cond_wait(&p->c, &p->m);
    if(p->shutdown && p->count == 0)
      break;
    p->count--;
    pthread_mutex_unlock(&p->m);
    pthread_mutex_lock(&done_lock);
    done++;
    pthread_mutex_unlock(&done_lock);
  }
  p->exited++;
  pthread_mutex_unlock(&p->m);
  return 0;
}

void destroy(struct pool *p)
{
  pthread_mutex_lock(&p->m);
  p->shutdown = 1;
  pthread_cond_broadcast(&p->c);
  pthread_mutex_unlock(&p->m);
  for(int i = 0; i < 2; i++)
    pthread_join(p->threads[i], 0);
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->m, 0);
  pthread_cond_init(&p->c, 0);
  p->count = 0;
  p->shutdown = 0;
  p->exited = 0;
  for(int i = 0; i < 2; i++)
    pthread_create(&p->threads[i], 0, worker, p);
  int added = 0;
  for(int i = 0; i < 3; i++)
  {
    pthread_mutex_lock(&p->m);
    if(p->count < 10)
    {
      p->count++;
      added++;
    }
    pthread_cond_signal(&p->c);
    pthread_mutex_unlock(&p->m);
  }
  destroy(p);
  assert(done == added);
  return 0;
}
