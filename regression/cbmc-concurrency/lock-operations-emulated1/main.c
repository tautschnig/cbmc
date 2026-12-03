#include <pthread.h>

int lk;
int x;

// (returns whatever cond is: no assume_abort_if_not)
void check(int cond)
{
  if(cond)
    return;
}

void __VERIFIER_atomic_acquire()
{
  check(lk == 0);
  lk = 1;
}

void __VERIFIER_atomic_release()
{
  lk = 0;
}

void *f(void *a)
{
  __VERIFIER_atomic_acquire();
  x = x + 1;
  __VERIFIER_atomic_release();
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  __VERIFIER_atomic_acquire();
  x = x + 1;
  __VERIFIER_atomic_release();
  return 0;
}
