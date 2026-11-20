#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int x;

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  assert(x >= 1);
  if(x < 100)
    x = x + 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  // the program's thread initialises x (without and with the mutex)
  // before it starts the threads: the invariant x >= 1 holds from the
  // first pthread_create on
  x = 1;
  pthread_mutex_lock(&m);
  x = 2;
  pthread_mutex_unlock(&m);
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
