#include <assert.h>
#include <pthread.h>

_Atomic int x;

void *writer(void *arg)
{
  x = 1;
  return 0;
}

void *reader(void *arg)
{
  // the writer may have run
  assert(x == 0);
  return 0;
}

int main()
{
  pthread_t a, b;
  pthread_create(&a, 0, writer, 0);
  pthread_create(&b, 0, reader, 0);
  return 0;
}
