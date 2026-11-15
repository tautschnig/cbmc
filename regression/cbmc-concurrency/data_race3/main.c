#include <pthread.h>

_Bool nondet_bool(void);

int a, b, x, y;
int *p;

void *thread(void *arg)
{
  // p is a or b
  *p = 1;
  // x is read only if y is set, which it never is
  if(y && x)
    return 0;
  return 0;
}

int main()
{
  p = nondet_bool() ? &a : &b;
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  // the object that the thread does not write
  if(p == &a)
    b = 2;
  else
    a = 2;
  x = 1;
  return 0;
}
