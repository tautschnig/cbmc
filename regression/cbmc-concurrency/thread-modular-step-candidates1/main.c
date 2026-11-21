#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int next = 1;

void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  // next + 2 <= 9 bounds next by 7 before the step, and by 9 after it
  if(next + 2 <= 9)
    next = next + 2;
  assert(next <= 9);
  // each write steps by 2: next stays odd
  assert(next % 2 == 1);
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
