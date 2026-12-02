#include <pthread.h>

// a plain write through a pointer that is not to an atomic type: no
// atomic access, a race with the atomic ones
_Atomic int flag;

void *thr(void *arg)
{
  flag = 1;
  int *plain = (int *)&flag;
  *plain = 2;
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
