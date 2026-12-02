#include <pthread.h>

// (the program declares an atomic type)
_Atomic int unused;
int x;

void *reader(void *arg)
{
  // a read through an atomic lvalue, and a plain read, of x
  int r = *(_Atomic int *)&x + x;
  return 0;
}

void *writer(void *arg)
{
  *(_Atomic int *)&x = 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, reader, 0);
  pthread_create(&t2, 0, writer, 0);
  return 0;
}
