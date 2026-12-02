#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int best = -1;
int data[4];

void *thr(void *arg)
{
  // the thread's own maximum first, in a loop (11_fmaxsymopt-zero)
  int mine = -1;
  for(int i = 0; i < 2; i++)
  {
    int e = data[i];
    if(e > mine)
      mine = e;
  }
  pthread_mutex_lock(&m);
  if(mine > best)
    best = mine;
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
