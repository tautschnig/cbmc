#include <pthread.h>

// a global struct with an atomic field that the threads update without
// a lock: atomic accesses race with none
struct counters
{
  _Atomic unsigned hits;
  int other;
};
struct counters stats;

void *thr(void *arg)
{
  stats.hits = stats.hits + 1;
  return 0;
}

int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, 0);
  return 0;
}
