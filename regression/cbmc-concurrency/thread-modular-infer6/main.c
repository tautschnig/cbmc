#include <assert.h>
#include <pthread.h>

void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);

_Bool s = 0;
_Bool l = 0;

void *thr(void *arg)
{
  // the invariant of the atomic sections is the assertion's condition,
  // !l || s, a candidate as the program's conditions are
  __VERIFIER_atomic_begin();
  assert(!l || s);
  __VERIFIER_atomic_end();
  __VERIFIER_atomic_begin();
  s = s || 1;
  __VERIFIER_atomic_end();
  __VERIFIER_atomic_begin();
  l = 1;
  __VERIFIER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
