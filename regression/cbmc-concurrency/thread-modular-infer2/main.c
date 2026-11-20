#include <assert.h>
#include <pthread.h>

typedef struct
{
  int count;
  int limit;
} counter_t;

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
counter_t counter;
int steps;

void increment(counter_t *c)
{
  if(c->count < c->limit)
    c->count++;
}

void *worker(void *arg)
{
  for(steps = 0; steps < 2; steps++)
  {
    pthread_mutex_lock(&m);
    increment(&counter);
    pthread_mutex_unlock(&m);
  }
  return 0;
}

int main()
{
  counter.limit = 3;
  pthread_t t;
  pthread_create(&t, 0, worker, 0);
  pthread_mutex_lock(&m);
  assert(counter.count <= 3);
  pthread_mutex_unlock(&m);
  pthread_join(t, 0);
  return 0;
}
