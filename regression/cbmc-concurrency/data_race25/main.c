#include <pthread.h>
#include <string.h>

_Atomic int flag;
int copy;

void *setter(void *arg)
{
  flag = 1;
  return 0;
}

void *copier(void *arg)
{
  // memcpy reads the bytes of flag through char *: no atomic access
  memcpy(&copy, &flag, sizeof(int));
  return 0;
}

int main()
{
  pthread_t t1, t2, t3;
  pthread_create(&t1, 0, setter, 0);
  pthread_create(&t2, 0, setter, 0);
  pthread_create(&t3, 0, copier, 0);
  return 0;
}
