#include <pthread.h>
#include <stdlib.h>

struct counter
{
  pthread_mutex_t lock;
  int count;
};

void *worker(void *arg)
{
  struct counter *c = arg;
  pthread_mutex_lock(&c->lock);
  if(c->count < 10)
    c->count++;
  pthread_mutex_unlock(&c->lock);
  return 0;
}

int main()
{
  struct counter *c = malloc(sizeof(struct counter));
  if(!c)
    return 0;
  pthread_mutex_init(&c->lock, 0);
  c->count = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, c);
  pthread_mutex_lock(&c->lock);
  if(c->count < 10)
    c->count++;
  pthread_mutex_unlock(&c->lock);
  int seen = c->count;
  __CPROVER_assert(seen == 1, "arbitrary");
  return 0;
}
