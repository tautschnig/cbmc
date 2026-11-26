#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// A pool with a ring buffer of jobs, as zstd's (lib/common/pool.c): the
// queue has no count, only a head, a tail and an "empty" flag. Main adds
// two jobs, waits until the ring is empty and no worker is busy, and then
// all jobs are done.
struct pool
{
  pthread_mutex_t m;
  pthread_cond_t pop;
  pthread_cond_t push;
  unsigned long head;
  unsigned long tail;
  unsigned long size;
  int empty;
  unsigned long busy;
};

pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER;
int done;

void *worker(void *arg)
{
  struct pool *p = arg;
  for(;;)
  {
    pthread_mutex_lock(&p->m);
    while(p->empty)
      pthread_cond_wait(&p->pop, &p->m);
    p->head = (p->head + 1) % p->size;
    p->busy++;
    p->empty = p->head == p->tail;
    pthread_mutex_unlock(&p->m);

    pthread_mutex_lock(&done_lock);
    done++;
    pthread_mutex_unlock(&done_lock);

    pthread_mutex_lock(&p->m);
    p->busy--;
    pthread_cond_signal(&p->push);
    pthread_mutex_unlock(&p->m);
  }
  return 0;
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->m, 0);
  pthread_cond_init(&p->pop, 0);
  pthread_cond_init(&p->push, 0);
  p->head = 0;
  p->tail = 0;
  p->size = 2;
  p->empty = 1;
  p->busy = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, p);
  pthread_create(&t, 0, worker, p);
  for(int i = 0; i < 2; i++)
  {
    pthread_mutex_lock(&p->m);
    while(p->head == (p->tail + 1) % p->size)
      pthread_cond_wait(&p->push, &p->m);
    p->empty = 0;
    p->tail = (p->tail + 1) % p->size;
    pthread_cond_signal(&p->pop);
    pthread_mutex_unlock(&p->m);
  }
  pthread_mutex_lock(&p->m);
  while(!p->empty || p->busy > 0)
    pthread_cond_wait(&p->push, &p->m);
  pthread_mutex_unlock(&p->m);
  pthread_mutex_lock(&done_lock);
  assert(done == 2);
  assert(done == 1);
  pthread_mutex_unlock(&done_lock);
  return 0;
}
