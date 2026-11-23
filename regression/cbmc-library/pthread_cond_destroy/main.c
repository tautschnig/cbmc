#include <assert.h>
#include <pthread.h>

int main()
{
  pthread_cond_t cond;
  pthread_cond_init(&cond, 0);
  int r = pthread_cond_destroy(&cond);
  assert(r == 0);
  return 0;
}
