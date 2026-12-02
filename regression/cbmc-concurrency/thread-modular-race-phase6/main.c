#include <pthread.h>

void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);
void __VERIFIER_atomic_acquire(int *m)
{
  __CPROVER_assume(*m == 0);
  *m = 1;
}
void __VERIFIER_atomic_release(int *m)
{
  __CPROVER_assume(*m == 1);
  *m = 0;
}

int m2;
int state;
unsigned top;

void init(void)
{
  top = 0;
}

void *thr(void *arg)
{
  __VERIFIER_atomic_acquire(&m2);
  switch(state)
  {
  case 0:
    // the first thread initialises top (in a function that only the
    // phase calls), before any other thread passes m2
    init();
    state = 1;
  case 1:
    __VERIFIER_atomic_release(&m2);
    __VERIFIER_atomic_begin();
    top = top + 1;
    __VERIFIER_atomic_end();
    break;
  }
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
