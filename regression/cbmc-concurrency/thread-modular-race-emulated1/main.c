#include <pthread.h>
int m;
int c;
void __VERIFIER_atomic_acquire(void) { __CPROVER_assume(m == 0); m = 1; }
void __VERIFIER_atomic_release(void) { __CPROVER_assume(m == 1); m = 0; }
void *thr(void *arg)
{
  __VERIFIER_atomic_acquire();
  c = c + 1;
  __VERIFIER_atomic_release();
  return 0;
}
void *breaker(void *arg)
{
  // frees the lock while another thread may hold it
  m = 0;
  return 0;
}
int main()
{
  pthread_t a, b, d;
  pthread_create(&a, 0, thr, 0);
  pthread_create(&b, 0, thr, 0);
  pthread_create(&d, 0, breaker, 0);
  return 0;
}
