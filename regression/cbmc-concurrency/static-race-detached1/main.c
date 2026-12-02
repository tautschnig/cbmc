// Racy: the thread is created detached, so pthread_join fails at once
// (EINVAL in glibc; undefined in POSIX) and main's write races with it.
#include <pthread.h>
int x;
void *t1(void *arg)
{
  x = 1;
  return 0;
}
int main(void)
{
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_t t;
  pthread_create(&t, &attr, t1, 0);
  pthread_join(t, 0);
  x = 2;
  return 0;
}
