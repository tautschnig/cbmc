#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
int ready;
int c;

// returns with m held, as pthread_cond_wait does
void wait_ready(void)
{
  if(!ready)
    pthread_cond_wait(&cv, &m);
}

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  wait_ready();
  c = 1;
  __CPROVER_assert(c == 1, "mutual exclusion");
  c = 0;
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
