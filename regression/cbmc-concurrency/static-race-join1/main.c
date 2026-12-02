#include <pthread.h>

int x;

void *b(void *arg)
{
  x = 1;
  return 0;
}

void *a(void *arg)
{
  pthread_t tb;
  pthread_create(&tb, 0, b, 0);
  pthread_join(tb, 0);
  return 0;
}

int main()
{
  pthread_t ta;
  pthread_create(&ta, 0, a, 0);
  pthread_join(ta, 0);
  x = 2;
  return 0;
}
