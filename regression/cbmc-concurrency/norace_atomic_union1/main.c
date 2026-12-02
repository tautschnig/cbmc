#include <pthread.h>

union value
{
  _Atomic int a;
  int b;
};
union value u;

void *thread(void *arg)
{
  u.a = u.a + 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
