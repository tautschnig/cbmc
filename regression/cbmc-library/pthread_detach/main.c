#include <assert.h>
#include <pthread.h>

void *start(void *arg)
{
  return arg;
}

int main()
{
  pthread_t t;
  if(pthread_create(&t, 0, start, 0) != 0)
    return 0;
  int r = pthread_detach(t);
  assert(r == 0);
  return 0;
}
