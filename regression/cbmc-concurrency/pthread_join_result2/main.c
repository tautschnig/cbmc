#include <assert.h>
#include <pthread.h>

static int B;

void *t(void *a)
{
  pthread_exit(&B);
  return 0;
}

int main(void)
{
  pthread_t th;
  void *res = 0;
  pthread_create(&th, 0, t, 0);
  pthread_join(th, &res);
  assert(res == &B);
  return 0;
}
