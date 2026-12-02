#include <pthread.h>

// (a variable of the type of the atomic member without the qualifier)
unsigned before;

struct counters
{
  _Atomic unsigned hits;
  int other;
};
struct counters stats;

void *thread(void *arg)
{
  stats.hits = stats.hits + 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
