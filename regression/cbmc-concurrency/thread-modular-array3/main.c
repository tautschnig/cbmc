#include <assert.h>
#include <pthread.h>

// A one-element array that the worker breaks for a while, under the
// mutex: main reads it without the mutex, and may see the broken value.
pthread_mutex_t m;
unsigned items[1];

void *worker(void *arg)
{
  pthread_mutex_lock(&m);
  items[0] = 9;
  items[0] = 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_mutex_init(&m, 0);
  pthread_create(&t, 0, worker, 0);
  unsigned seen = items[0];
  assert(seen < 4);
  return 0;
}
