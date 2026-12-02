#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int c;

void *thr(void *arg)
{
  // without m: races with main's write
  int r = c;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thr, 0);
  pthread_mutex_lock(&m);
  c = 1;
  pthread_mutex_unlock(&m);
  return 0;
}
