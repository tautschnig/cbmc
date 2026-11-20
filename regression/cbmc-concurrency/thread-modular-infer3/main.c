#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
unsigned value;

void *increment(void *arg)
{
  unsigned v;
  pthread_mutex_lock(&m);
  if(value == 1000)
  {
    pthread_mutex_unlock(&m);
    return 0;
  }
  v = value;
  value = v + 1;
  pthread_mutex_unlock(&m);
  // without the mutex: whatever the others wrote since, never less
  assert(value > v);
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, increment, 0);
  pthread_create(&t2, 0, increment, 0);
  return 0;
}
