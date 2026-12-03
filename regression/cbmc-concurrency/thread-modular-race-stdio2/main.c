#include <pthread.h>
#include <stdio.h>

void *thread(void *arg)
{
  // the _unlocked functions leave the locking of the stream to the caller
  fputc_unlocked('t', stderr);
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
