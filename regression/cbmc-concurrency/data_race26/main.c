#include <pthread.h>

union value
{
  _Atomic int a;
  int b;
};
union value u;

void *atomic_writer(void *arg)
{
  u.a = 1;
  return 0;
}

void *plain_writer(void *arg)
{
  // a plain access of the memory of the atomic member
  u.b = 2;
  return 0;
}

int main()
{
  pthread_t t1, t2, t3;
  pthread_create(&t1, 0, atomic_writer, 0);
  pthread_create(&t2, 0, atomic_writer, 0);
  pthread_create(&t3, 0, plain_writer, 0);
  return 0;
}
