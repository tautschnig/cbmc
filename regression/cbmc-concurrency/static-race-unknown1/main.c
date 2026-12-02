#include <pthread.h>

int x;

void *t(void *arg)
{
  x = x + 1;
  return 0;
}

int main()
{
  pthread_t a;
  pthread_create(&a, 0, t, 0);
  x = 2;
  return 0;
}
