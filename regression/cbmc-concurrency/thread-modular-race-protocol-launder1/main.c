#include <pthread.h>
#include <stdint.h>

int x;
union pun
{
  uintptr_t i;
  int *p;
};

void *f(void *arg)
{
  union pun v;
  // a pointer to x, made up from an integer through a union
  v.i = (uintptr_t)&x;
  *v.p = 1;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  x = 2;
  pthread_join(t, 0);
  return 0;
}
