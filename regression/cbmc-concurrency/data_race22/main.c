#include <pthread.h>

struct counters
{
  _Atomic unsigned hits;
  int other;
};
struct counters stats;

void *reader(void *arg)
{
  unsigned seen = stats.hits;
  return 0;
}

void *resetter(void *arg)
{
  struct counters zero = {0, 0};
  // writes the struct as a whole: no atomic access of its atomic member
  stats = zero;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, reader, 0);
  pthread_create(&t2, 0, resetter, 0);
  return 0;
}
