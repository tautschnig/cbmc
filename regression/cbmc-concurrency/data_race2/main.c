#include <pthread.h>

_Bool nondet_bool(void);

int a[4];

void *thread(void *arg)
{
  int i = (int)(long)arg;
  a[i] = 1;
  return 0;
}

int main()
{
  int k = nondet_bool() ? 1 : 2;
  pthread_t t;
  pthread_create(&t, 0, thread, (void *)(long)k);
  a[0] = 2;
#ifdef READ
  return a[k];
#else
  return 0;
#endif
}
