#include <pthread.h>

_Atomic int counter;
_Atomic int *const shared = &counter;

void *thread(void *arg)
{
  *shared = *shared + 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
