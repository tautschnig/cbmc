#include <pthread.h>

_Atomic int a;
int b;

void *thread(void *arg)
{
  a = 1;
  b = 1;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  int r = a;
  return r + b;
}
