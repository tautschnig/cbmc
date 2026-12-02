#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t m2 = PTHREAD_MUTEX_INITIALIZER;
int state;
unsigned top;

void *thr(void *arg)
{
  pthread_mutex_lock(&m2);
  if(state == 0)
    top = 0;
  // the gate stays open: another thread initialises top too, while this
  // one increments it
  pthread_mutex_unlock(&m2);
  pthread_mutex_lock(&m);
  top = top + 1;
  pthread_mutex_unlock(&m);
  pthread_mutex_lock(&m2);
  state = 1;
  pthread_mutex_unlock(&m2);
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
