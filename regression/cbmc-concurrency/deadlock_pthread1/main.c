#include <pthread.h>

pthread_mutex_t m1 = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t m2 = PTHREAD_MUTEX_INITIALIZER;

void *thread(void *arg)
{
#ifdef SAME_ORDER
  pthread_mutex_lock(&m1);
  pthread_mutex_lock(&m2);
#else
  pthread_mutex_lock(&m2);
  pthread_mutex_lock(&m1);
#endif
  pthread_mutex_unlock(&m1);
  pthread_mutex_unlock(&m2);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  pthread_mutex_lock(&m1);
  pthread_mutex_lock(&m2);
  pthread_mutex_unlock(&m2);
  pthread_mutex_unlock(&m1);
  pthread_join(t, 0);
  return 0;
}
