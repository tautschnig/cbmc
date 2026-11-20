#include <assert.h>
#include <pthread.h>

void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);
void __VERIFIER_assume(int);

// a lock that the program implements itself (as in SV-COMP's pthread-ext)
int lock = 0;
int x = 0;

void __VERIFIER_atomic_acquire()
{
  __VERIFIER_assume(lock == 0);
  lock = 1;
}

void __VERIFIER_atomic_release()
{
  __VERIFIER_assume(lock == 1);
  lock = 0;
}

void *thr(void *arg)
{
  __VERIFIER_atomic_acquire();
  if(x < 10)
    x = x + 1;
  assert(x >= 1 && x <= 10);
  __VERIFIER_atomic_release();
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
