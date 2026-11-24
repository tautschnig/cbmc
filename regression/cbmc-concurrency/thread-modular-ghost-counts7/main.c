#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// a pool, as threadpool's: the workers leave once it shuts down and its
// queue is empty; but a worker may also leave with a job it took
struct pool
{
  pthread_mutex_t lock;
  int count;    // the jobs queued
  int shutdown; // whether no more jobs come
  int left;     // the workers that left
};

pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER;
int done; // the jobs done
int nondet(void);

void *worker(void *arg)
{
  struct pool *p = arg;
  for(;;)
  {
    pthread_mutex_lock(&p->lock);
    if(p->count == 0 && p->shutdown)
      break;
    if(p->count == 0)
    {
      pthread_mutex_unlock(&p->lock);
      continue;
    }
    p->count -= 1;
    pthread_mutex_unlock(&p->lock);
    if(nondet())
      return 0;
    pthread_mutex_lock(&done_lock);
    done++;
    pthread_mutex_unlock(&done_lock);
  }
  p->left += 1;
  pthread_mutex_unlock(&p->lock);
  return 0;
}

int add(struct pool *p)
{
  int added = 0;
  pthread_mutex_lock(&p->lock);
  if(!p->shutdown)
  {
    p->count += 1;
    added = 1;
  }
  pthread_mutex_unlock(&p->lock);
  return added;
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->lock, 0);
  p->count = 0;
  p->shutdown = 0;
  p->left = 0;
  pthread_t t[2];
  for(int i = 0; i < 2; ++i)
    pthread_create(&t[i], 0, worker, p);
  int added = 0;
  for(int i = 0; i < 3; ++i)
    added += add(p);
  pthread_mutex_lock(&p->lock);
  p->shutdown = 1;
  pthread_mutex_unlock(&p->lock);
  for(int i = 0; i < 2; ++i)
    pthread_join(t[i], 0);
  // not all the jobs added need be done
  pthread_mutex_lock(&done_lock);
  assert(done == added);
  pthread_mutex_unlock(&done_lock);
  return 0;
}
