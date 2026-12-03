#include <assert.h>
#include <pthread.h>
void *t(void *arg)
{
  assert(*(int *)arg == 1);
  return 0;
}
int main()
{
  pthread_t th;
  int q = 1;
  pthread_create(&th, 0, t, &q);
  q = 2;
  pthread_join(th, 0);
  return 0;
}
