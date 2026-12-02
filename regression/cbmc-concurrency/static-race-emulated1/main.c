// The acquire stores 256 into an unsigned char lock, i.e. 0: the lock stays
// free and both threads enter the critical section.
#include <pthread.h>
unsigned char lk;
int x;
void __VERIFIER_atomic_acquire()
{
  __VERIFIER_assume(lk == 0);
  lk = 256;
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
