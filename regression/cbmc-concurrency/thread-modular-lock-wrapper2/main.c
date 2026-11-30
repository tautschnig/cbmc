#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int c;

void unlock(void)
{
  pthread_mutex_unlock(&m);
}

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  c = 1;
  unlock();
  // after the release in unlock(): no longer protected
  c = 2;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  return 0;
}
