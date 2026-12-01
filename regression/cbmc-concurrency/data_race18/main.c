#include <pthread.h>

// more rows than field sensitivity expands (64 by default)
int b[100][100];

void *t1(void *arg)
{
  b[3][0] = 1;
  return 0;
}

void *t2(void *arg)
{
  b[3][1] = 2;
  return 0;
}

int main()
{
  pthread_t x, y;
  pthread_create(&x, 0, t1, 0);
  pthread_create(&y, 0, t2, 0);
  return 0;
}
