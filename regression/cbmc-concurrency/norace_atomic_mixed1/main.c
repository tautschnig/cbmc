#include <pthread.h>

_Atomic int flag;

void *thread(void *arg)
{
  int c;
  __CPROVER_assume(!c);
  // the plain read through int * does not happen; the atomic read does
  int r = c ? *(int *)&flag : flag;
  flag = r + 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
