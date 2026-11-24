#include <assert.h>
#include <pthread.h>

// A flag that tells whether the producer set the value: the consumer
// expects 5, but the producer may set 6.
pthread_mutex_t m;
_Bool ready;
int value;
int nondet_int(void);

void *producer(void *arg)
{
  pthread_mutex_lock(&m);
  value = 5;
  if(nondet_int())
    value = 6;
  ready = 1;
  pthread_mutex_unlock(&m);
  return 0;
}

void *consumer(void *arg)
{
  pthread_mutex_lock(&m);
  if(ready)
    assert(value == 5);
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t p, c;
  pthread_mutex_init(&m, 0);
  pthread_create(&p, 0, producer, 0);
  pthread_create(&c, 0, consumer, 0);
  return 0;
}
