#include <pthread.h>
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int c;
void lock(void)
{
  pthread_mutex_lock(&m);
}
void unlock(void)
{
  pthread_mutex_unlock(&m);
}
void *thr(void *arg)
{
  lock();
  c = 1;
  __CPROVER_assert(c == 1, "mutual exclusion");
  c = 0;
  unlock();
  return 0;
}
int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  return 0;
}
