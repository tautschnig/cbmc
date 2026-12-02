#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int best = -1;
int data[4];

void *thr(void *arg)
{
  int i = __VERIFIER_nondet_int();
  if(i < 0 || i >= 4)
    return 0;
  int e = data[i];
  pthread_mutex_lock(&m);
  if(e > best)
    best = e;
  else
    best = e - 1; // back to the initial value
  pthread_mutex_unlock(&m);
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
