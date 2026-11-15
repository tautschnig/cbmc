#include <pthread.h>

int x;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void *thread(void *arg)
{
#ifdef LOCK
  pthread_mutex_lock(&m);
#endif
  x = 1;
#ifdef LOCK
  pthread_mutex_unlock(&m);
#endif
  return 0;
}

int main()
{
  // before the thread is created: no race
  x = 0;
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
#ifdef LOCK
  pthread_mutex_lock(&m);
#endif
  int r = x;
#ifdef LOCK
  pthread_mutex_unlock(&m);
#endif
  pthread_join(t, 0);
  // after the join: no race
  return r + x;
}
