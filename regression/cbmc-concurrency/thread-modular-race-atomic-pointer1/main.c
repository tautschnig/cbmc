#include <pthread.h>

// a global atomic counter that the threads update through a pointer
_Atomic int counter;
_Atomic int *const shared = &counter;

void *thr(void *arg)
{
  *shared = *shared + 1;
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
