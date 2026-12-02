#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
unsigned c;

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  c = c + 1;
  pthread_mutex_unlock(&m);
  // without m: races with another thread's write
  int r = c;
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
