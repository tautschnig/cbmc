#include <pthread.h>
#include <stdlib.h>

// The workers of a pool count under its mutex; a function joins them in a
// loop: the runtime's join havocs the pool's protected fields, which the
// loop's contract must havoc too.
struct pool
{
  pthread_mutex_t m;
  int count;
  pthread_t threads[2];
};

void *worker(void *arg)
{
  struct pool *p = arg;
  pthread_mutex_lock(&p->m);
  if(p->count < 10)
    p->count++;
  pthread_mutex_unlock(&p->m);
  return 0;
}

void join_all(struct pool *p)
{
  for(int i = 0; i < 2; i++)
    pthread_join(p->threads[i], 0);
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->m, 0);
  p->count = 0;
  for(int i = 0; i < 2; i++)
    pthread_create(&p->threads[i], 0, worker, p);
  join_all(p);
  return 0;
}
