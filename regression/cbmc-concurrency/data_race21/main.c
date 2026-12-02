#include <pthread.h>

struct counters
{
  _Atomic unsigned hits;
  int other;
};
struct counters stats;
struct counters snapshot;

void *counter(void *arg)
{
  stats.hits = stats.hits + 1;
  return 0;
}

void *copier(void *arg)
{
  // reads the struct as a whole: no atomic access of its atomic member
  snapshot = stats;
  return 0;
}

int main()
{
  pthread_t t1, t2, t3;
  pthread_create(&t1, 0, counter, 0);
  pthread_create(&t2, 0, counter, 0);
  pthread_create(&t3, 0, copier, 0);
  return 0;
}
