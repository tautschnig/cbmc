#include <pthread.h>
#include <stdlib.h>

struct pool
{
  pthread_mutex_t m;
  pthread_cond_t c;
  int started;
  int shutdown;
  int count;
  pthread_t *threads;
};

void *worker(void *arg)
{
  struct pool *p = arg;
  for(;;)
  {
    pthread_mutex_lock(&p->m);
    while(p->count == 0 && !p->shutdown)
      pthread_cond_wait(&p->c, &p->m);
    if(p->shutdown)
      break;
    p->count--;
    pthread_mutex_unlock(&p->m);
  }
  p->started--;
  pthread_mutex_unlock(&p->m);
  return 0;
}

struct pool *create(int n)
{
  if(n <= 0 || n > 64)
    return 0;
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  p->threads = malloc(n * sizeof(pthread_t));
  if(!p->threads)
    return 0;
  pthread_mutex_init(&p->m, 0);
  pthread_cond_init(&p->c, 0);
  p->started = 0;
  p->shutdown = 0;
  p->count = 0;
  for(int i = 0; i < n; i++)
  {
    pthread_create(&p->threads[i], 0, worker, p);
    p->started++;
  }
  return p;
}

void add(struct pool *p)
{
  pthread_mutex_lock(&p->m);
  if(p->count < 10)
    p->count++;
  pthread_cond_signal(&p->c);
  pthread_mutex_unlock(&p->m);
}

int main()
{
  struct pool *p = create(1);
  if(!p)
    return 0;
  for(int i = 0; i < 3; i++)
    add(p);
  pthread_mutex_lock(&p->m);
  p->shutdown = 1;
  pthread_cond_broadcast(&p->c);
  pthread_mutex_unlock(&p->m);
  return 0;
}
