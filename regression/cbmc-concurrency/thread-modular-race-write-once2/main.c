#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int best = -1;
int data[4] = {0, 1, 2, 3};

void *thr(void *arg)
{
  int i = __VERIFIER_nondet_int();
  if(i < 0 || i >= 4)
    return 0;
  int e = data[i];
  pthread_mutex_lock(&m);
  // data differs: later threads write best too
  if(e > best)
    best = e;
  pthread_mutex_unlock(&m);
  // races with those later writes
  int seen = best;
  (void)seen;
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
