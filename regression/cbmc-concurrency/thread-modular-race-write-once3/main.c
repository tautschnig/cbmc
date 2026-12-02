#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int best = -1;
int data[4];

void *thr(void *arg)
{
  // before the thread's own critical section: races with the first write
  int early = best;
  (void)early;
  int i = __VERIFIER_nondet_int();
  if(i < 0 || i >= 4)
    return 0;
  int e = data[i];
  pthread_mutex_lock(&m);
  if(e > best)
    best = e;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
