#include <assert.h>
#include <pthread.h>

void *thr(void *arg)
{
  int *p = arg;
  *p = 1;
  // the other thread may write 2 between the write and the assertion
  assert(*p == 1);
  return 0;
}

void *thr2(void *arg)
{
  int *p = arg;
  *p = 2;
  return 0;
}

int main()
{
  int x = 0;
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, &x);
  pthread_create(&t2, 0, thr2, &x);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  return 0;
}
