#include <pthread.h>
#include <stdlib.h>

// A bounded queue: main adds items while the queue is not full, waiting on
// push while it holds the mutex; the index p->n is within the items after
// the wait only by the lock invariant "0 <= p->n <= 4".
struct queue
{
  pthread_mutex_t m;
  pthread_cond_t push;
  pthread_cond_t pop;
  int items[4];
  int n;
};

void *worker(void *arg)
{
  struct queue *q = arg;
  pthread_mutex_lock(&q->m);
  while(q->n == 0)
    pthread_cond_wait(&q->pop, &q->m);
  q->n--;
  pthread_cond_signal(&q->push);
  pthread_mutex_unlock(&q->m);
  return 0;
}

int main()
{
  struct queue *q = malloc(sizeof(struct queue));
  if(!q)
    return 0;
  pthread_mutex_init(&q->m, 0);
  pthread_cond_init(&q->push, 0);
  pthread_cond_init(&q->pop, 0);
  q->n = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, q);
  pthread_mutex_lock(&q->m);
  while(q->n == 4)
    pthread_cond_wait(&q->push, &q->m);
  q->items[q->n] = 1;
  q->n++;
  pthread_cond_signal(&q->pop);
  pthread_mutex_unlock(&q->m);
  return 0;
}
