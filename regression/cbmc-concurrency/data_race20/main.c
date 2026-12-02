#include <pthread.h>

struct counters
{
  _Atomic unsigned hits;
  int other;
};
struct counters stats;

void *thread(void *arg)
{
  stats.hits = stats.hits + 1;
  // a plain access of the atomic field
  unsigned *plain = (unsigned *)&stats.hits;
  *plain = 0;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
