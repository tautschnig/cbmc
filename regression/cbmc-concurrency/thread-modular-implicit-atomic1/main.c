#include <assert.h>
#include <pthread.h>

int __VERIFIER_nondet_int(void);
void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);

int seed;

void __VERIFIER_atomic_CAS(int *v, int e, int u, int *r)
{
  if(*v == e)
  {
    *v = u;
    *r = 1;
  }
  else
    *r = 0;
}

void *thr(void *arg)
{
  if(__VERIFIER_nondet_int())
  {
    // a plain store, a single access: atomic
    seed = 1;
    __VERIFIER_atomic_begin();
    assert(seed != 0);
    __VERIFIER_atomic_end();
  }
  else
  {
    int read, next, ok;
    __VERIFIER_atomic_begin();
    read = seed;
    __VERIFIER_atomic_end();
    next = __VERIFIER_nondet_int();
    if(next != 0)
      __VERIFIER_atomic_CAS(&seed, read, next, &ok);
  }
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
