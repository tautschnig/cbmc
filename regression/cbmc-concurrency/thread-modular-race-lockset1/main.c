#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
unsigned v;

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  unsigned x = v;
  // every write holds m and the atomic sections
  __CPROVER_atomic_begin();
  v = x + 1;
  __CPROVER_atomic_end();
  pthread_mutex_unlock(&m);
  // a read in an atomic section, without m: ordered with every write
  __CPROVER_atomic_begin();
  unsigned r = v;
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
