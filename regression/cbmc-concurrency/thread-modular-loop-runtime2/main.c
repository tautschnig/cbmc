#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

struct pool
{
  pthread_mutex_t m;
  pthread_cond_t c;
  int ready;
  int count;
};

void *worker(void *arg)
{
  struct pool *p = arg;
  pthread_mutex_lock(&p->m);
  p->count = 1;
  p->ready = 1;
  pthread_cond_signal(&p->c);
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
  p->ready = 0;
  p->count = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, p);
  pthread_mutex_lock(&p->m);
  int before = p->count;
  while(!p->ready)
    pthread_cond_wait(&p->c, &p->m);
  assert(p->count == before);
  pthread_mutex_unlock(&p->m);
  return 0;
}
