#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// a global pointer to a mutex that main changes while a thread runs (see
// thread-modular-pointer-mutex1)
pthread_mutex_t *lock1;
pthread_mutex_t *lock2;
int x = 0;
int y = 0;

void *thr(void *arg)
{
  pthread_mutex_lock(lock1);
  x = x + 1;
  assert(x == 1);
  x = x - 1;
  pthread_mutex_unlock(lock1);
  pthread_mutex_lock(lock2);
  if(y < 10)
    y = y + 1;
  assert(y >= 1);
  pthread_mutex_unlock(lock2);
  return 0;
}

int main()
{
  lock1 = malloc(sizeof(pthread_mutex_t));
  lock2 = malloc(sizeof(pthread_mutex_t));
  if(!lock1 || !lock2)
    return 0;
  pthread_mutex_init(lock1, 0);
  pthread_mutex_init(lock2, 0);
  pthread_t t;
  pthread_create(&t, 0, thr, 0);
  lock1 = malloc(sizeof(pthread_mutex_t));
  if(lock1)
    pthread_mutex_init(lock1, 0);
  while(1)
    pthread_create(&t, 0, thr, 0);
}
