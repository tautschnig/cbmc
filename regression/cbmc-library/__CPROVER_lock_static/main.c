#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int count;

void *worker(void *arg)
{
  pthread_mutex_lock(&m);
  // the lock invariant (inferred: 0 <= count <= 2) holds here
  if(count < 2)
    count++;
  assert(count <= 2);
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, worker, 0);
  pthread_mutex_lock(&m);
  if(count > 0)
    count--;
  pthread_mutex_unlock(&m);
  pthread_join(t, 0);
  return 0;
}
