#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
int ready;
int c;

void wait_ready(void)
{
  if(!ready)
    pthread_cond_wait(&cv, &m);
}

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  int old = c;
  wait_ready();
  // the wait released m: another thread may have changed c
  __CPROVER_assert(c == old, "c unchanged across the wait");
  c = 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  pthread_mutex_lock(&m);
  ready = 1;
  pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&m);
  return 0;
}
