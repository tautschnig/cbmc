#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int done;

void *worker(void *arg)
{
  pthread_mutex_lock(&m);
  done++;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t[2];
  for(int i = 0; i < 2; i++)
    pthread_create(&t[i], 0, worker, 0);
  for(int i = 0; i < 2; i++)
    pthread_join(t[i], 0);
  pthread_mutex_lock(&m);
  assert(done == 2);
  pthread_mutex_unlock(&m);
  return 0;
}
