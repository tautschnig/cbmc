#include <assert.h>
#include <pthread.h>

// main reads an atomic field that a thread writes without a lock: it may
// see the thread's value (the normal modular mode)
struct counters
{
  _Atomic int hits;
  int other;
};
struct counters stats;

void *thr(void *arg)
{
  stats.hits = 5;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thr, 0);
  int seen = stats.hits;
  assert(seen == 0);
  return 0;
}
