#include <pthread.h>

int w;

void *thread(void *arg)
{
  w = 1;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  // nothing reads w
  w = 2;
  return 0;
}
