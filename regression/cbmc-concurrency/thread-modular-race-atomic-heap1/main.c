#include <pthread.h>
#include <stdlib.h>

_Atomic int *p;

void *thread(void *arg)
{
  *p = *p + 1;
  return 0;
}

int main()
{
  p = malloc(sizeof(_Atomic int));
  if(!p)
    return 0;
  *p = 0;
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
