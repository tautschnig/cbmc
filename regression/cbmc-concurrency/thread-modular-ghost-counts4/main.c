#include <pthread.h>
#include <stdlib.h>

// a pool, which its workers reach through their argument
struct pool
{
  pthread_mutex_t lock;
  int count; // the jobs queued
};

pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER;
int done; // the jobs done

void *worker(void *arg)
{
  struct pool *p = arg;
  for(int k = 0; k < 2; ++k)
  {
    pthread_mutex_lock(&p->lock);
    if(p->count == 0)
    {
      pthread_mutex_unlock(&p->lock);
      continue;
    }
    p->count -= 1;
    pthread_mutex_unlock(&p->lock);
    pthread_mutex_lock(&done_lock);
    // at most the jobs taken, at most the jobs added
    done++;
    pthread_mutex_unlock(&done_lock);
  }
  return 0;
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->lock, 0);
  p->count = 0;
  pthread_t t[2];
  for(int i = 0; i < 2; ++i)
    pthread_create(&t[i], 0, worker, p);
  for(int i = 0; i < 3; ++i)
  {
    pthread_mutex_lock(&p->lock);
    p->count += 1;
    pthread_mutex_unlock(&p->lock);
  }
  return 0;
}
