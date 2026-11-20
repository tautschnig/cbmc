#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t empty = PTHREAD_COND_INITIALIZER;
pthread_cond_t full = PTHREAD_COND_INITIALIZER;
int num;

void *producer(void *arg)
{
  pthread_mutex_lock(&m);
  // (a loop that holds m at its head: the lock invariant is a candidate
  // of its own invariant)
  while(num > 0)
    pthread_cond_wait(&empty, &m);
  num++;
  pthread_mutex_unlock(&m);
  pthread_cond_signal(&full);
  return 0;
}

void *consumer(void *arg)
{
  pthread_mutex_lock(&m);
  while(num == 0)
    pthread_cond_wait(&full, &m);
  num--;
  pthread_mutex_unlock(&m);
  pthread_cond_signal(&empty);
  return 0;
}

int main()
{
  num = 1;
  pthread_t t1, t2;
  pthread_create(&t1, 0, producer, 0);
  pthread_create(&t2, 0, consumer, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  assert(num == 1);
  return 0;
}
