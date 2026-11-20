#include <assert.h>
#include <pthread.h>

int __VERIFIER_nondet_int(void);
void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int seed = 1;

void *thr(void *arg)
{
  // a read without m: it sees an arbitrary value, but one that the
  // two-state candidate "seed never becomes 0" (each write keeps seed or
  // writes another value than 0) constrains
  __VERIFIER_atomic_begin();
  assert(seed != 0);
  __VERIFIER_atomic_end();
  pthread_mutex_lock(&m);
  int next = __VERIFIER_nondet_int();
  if(next == 0)
    next = 1;
  __VERIFIER_atomic_begin();
  seed = next;
  __VERIFIER_atomic_end();
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
