#include <assert.h>
#include <pthread.h>

int v;

void *thr(void *arg)
{
  int old = v;
  v = old + 1;
  // another thread may write v between the two accesses
  assert(v == old + 1);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thr, 0);
  thr(0);
  return 0;
}
