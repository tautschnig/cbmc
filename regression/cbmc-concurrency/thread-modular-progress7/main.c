#include <assert.h>
#include <pthread.h>

// as thread-modular-progress6, but the producer adds twice in some
// iterations: amount reaches 20
int amount;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
_Bool nondet_bool(void);

void *producer(void *arg)
{
  for(int i = 0; i < 10; i++)
  {
    pthread_mutex_lock(&m);
    if(nondet_bool())
      amount++;
    amount++;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

void *consumer(void *arg)
{
  for(int i = 0; i < 10; i++)
  {
    pthread_mutex_lock(&m);
    if(nondet_bool())
      amount--;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

int main()
{
  pthread_t p, c;
  pthread_create(&p, 0, producer, 0);
  pthread_create(&c, 0, consumer, 0);
  pthread_mutex_lock(&m);
  assert(amount >= -10 && amount <= 10);
  pthread_mutex_unlock(&m);
  return 0;
}
