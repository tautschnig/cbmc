#include <assert.h>
#include <pthread.h>

int x;

void *thread(void *arg)
{
  x = 1;
  return 0;
}

int main()
{
  assert(x == 0);
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  x = 2;
  pthread_join(t, 0);
  assert(x == 1 || x == 2);
  return 0;
}
