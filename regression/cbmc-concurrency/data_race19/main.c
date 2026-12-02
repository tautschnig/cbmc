#include <pthread.h>

_Atomic int flag;

void *thread(void *arg)
{
  flag = 1;
  // a write through an lvalue that is not atomic: a plain access of the
  // atomic object
  int *plain = (int *)&flag;
  *plain = 2;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
