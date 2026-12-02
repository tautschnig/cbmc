#include <pthread.h>

// an array of atomic counters that the threads update without a lock
_Atomic unsigned slots[4];

void *thr(void *arg)
{
  int i = __VERIFIER_nondet_int();
  if(i < 0 || i >= 4)
    return 0;
  slots[i] = slots[i] + 1;
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
