#include <pthread.h>

struct counter
{
  _Atomic unsigned hits;
  int other;
};
// more elements than field sensitivity divides: one object in the equation
struct counter table[100];

void *thread(void *arg)
{
  unsigned i;
  __CPROVER_assume(i < 100);
  table[i].hits = table[i].hits + 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
