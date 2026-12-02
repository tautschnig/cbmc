// The program's own pthread_mutex_lock/unlock (no-ops) replace CBMC's
// models, so nothing is locked.
#include <pthread.h>
int x;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int pthread_mutex_lock(pthread_mutex_t *p)
{
  (void)p;
  return 0;
}
int pthread_mutex_unlock(pthread_mutex_t *p)
{
  (void)p;
  return 0;
}
void *t(void *arg)
{
  pthread_mutex_lock(&m);
  x = x + 1;
  pthread_mutex_unlock(&m);
  return 0;
}
int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  pthread_mutex_lock(&m);
  x = x + 1;
  pthread_mutex_unlock(&m);
  return 0;
}
