#include <pthread.h>

struct counter
{
  _Atomic unsigned hits;
  int other;
};
struct counter table[100];

void *reader(void *arg)
{
  unsigned i;
  __CPROVER_assume(i < 100);
  // an atomic and a plain read of the array in one instruction
  int r = table[i].hits + table[i].other;
  return 0;
}

void *writer(void *arg)
{
  unsigned i;
  __CPROVER_assume(i < 100);
  __CPROVER_atomic_begin();
  table[i].other = 1;
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, reader, 0);
  pthread_create(&t2, 0, writer, 0);
  return 0;
}
