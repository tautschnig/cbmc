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
  pthread_join(t, 0);
  __CPROVER_assert(c->count == 1, "the thread may have counted");
  __CPROVER_assert(c->count >= 0 && c->count <= 10, "the invariant");
  return 0;
}
