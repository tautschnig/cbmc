#include <assert.h>
#include <pthread.h>

void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);

unsigned value;

// The program's own atomic function: its body is the program's code (the
// thread-modular checks of its accesses are instrumented, as elsewhere).
void __VERIFIER_atomic_inc(unsigned *v)
{
  *v = *v + 1;
}

void *thr(void *arg)
{
  unsigned v;
  __VERIFIER_atomic_begin();
  v = value;
  __VERIFIER_atomic_end();
  assert(v != 0 || v == 0);
  __VERIFIER_atomic_inc(&value);
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
