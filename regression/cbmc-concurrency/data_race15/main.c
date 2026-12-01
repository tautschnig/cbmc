#include <pthread.h>

// more elements than field sensitivity expands (64 by default)
int a[100];
int i, j;

void *t1(void *arg)
{
  a[i] = 1;
  return 0;
}

void *t2(void *arg)
{
  a[j] = 2;
  return 0;
}

int main()
{
  i = 0;
#ifdef SAME
  j = 0;
#else
  j = 1;
#endif
  pthread_t x, y;
  pthread_create(&x, 0, t1, 0);
  pthread_create(&y, 0, t2, 0);
  return 0;
}
