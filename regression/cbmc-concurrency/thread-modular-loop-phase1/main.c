#include <pthread.h>
#include <stdlib.h>

// As mbrossard/threadpool: main counts the started workers without the
// mutex while they run, until it sets shutdown under the mutex; then the
// workers count themselves down under it.
struct pool
{
  pthread_mutex_t m;
  pthread_cond_t c;
  int started;
  int shutdown;
  int count;
};

void *worker(void *arg)
{
  struct pool *p = arg;
  pthread_mutex_lock(&p->m);
  while(p->count == 0 && !p->shutdown)
    pthread_cond_wait(&p->c, &p->m);
  if(p->shutdown)
  {
    p->started--;
    pthread_mutex_unlock(&p->m);
    return 0;
  }
  p->count--;
  pthread_mutex_unlock(&p->m);
  return 0;
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->m, 0);
  pthread_cond_init(&p->c, 0);
  p->started = 0;
  p->shutdown = 0;
  p->count = 0;
  pthread_t t;
  for(int i = 0; i < 2; i++)
  {
    pthread_create(&t, 0, worker, p);
    p->started++;
  }
  pthread_mutex_lock(&p->m);
  p->shutdown = 1;
  pthread_cond_broadcast(&p->c);
  pthread_mutex_unlock(&p->m);
  return 0;
}
