#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int x;

void *worker(void *arg)
{
  pthread_mutex_lock(&m);
  x = 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t[4];
  // (pthread_create writes the thread's identity into t[i], which the
  // loop's write set needs)
  for(int i = 0; i < 4; i++)
    pthread_create(&t[i], 0, worker, 0);
  for(int i = 0; i < 4; i++)
    pthread_join(t[i], 0);
  return 0;
}
