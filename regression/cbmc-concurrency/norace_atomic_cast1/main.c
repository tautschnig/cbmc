#include <pthread.h>

int x;

void *thread(void *arg)
{
  // atomic accesses (through an lvalue of atomic type) of a plain object
  _Atomic int *atomic = (_Atomic int *)&x;
  *atomic = *atomic + 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
