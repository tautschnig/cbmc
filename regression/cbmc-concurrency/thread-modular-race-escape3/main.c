#include <pthread.h>

int r1, r2;

void *t1(void *arg)
{
  r1 = *(int *)arg;
  return 0;
}

void *t2(void *arg)
{
  r2 = *(int *)arg;
  return 0;
}

int main()
{
  pthread_t th1, th2;
  int q = 1;
  pthread_create(&th1, 0, t1, &q);
  pthread_create(&th2, 0, t2, &q);
  // q is written only after the threads end: no race
  pthread_join(th1, 0);
  pthread_join(th2, 0);
  q = 2;
  return 0;
}
