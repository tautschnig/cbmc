#include <pthread.h>

int a[100];

void *t1(void *arg)
{
  a[5] = 1;
  return 0;
}

void *t2(void *arg)
{
  int r = a[5];
  return 0;
}

int main()
{
  pthread_t x, y;
  pthread_create(&x, 0, t1, 0);
  pthread_create(&y, 0, t2, 0);
  return 0;
}
