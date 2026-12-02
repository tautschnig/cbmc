#include <pthread.h>

unsigned c;

void *thr(void *arg)
{
  __CPROVER_atomic_begin();
  c = c + 1;
  __CPROVER_atomic_end();
  // outside the atomic sections: races with another thread's write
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
