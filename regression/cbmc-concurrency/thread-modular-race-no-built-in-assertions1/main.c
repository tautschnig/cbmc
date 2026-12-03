#include <pthread.h>
int r;
int q;
void *t(void *arg)
{
  r = *(int *)arg;
  return 0;
}
int main()
{
  pthread_t th;
  q = 1;
  pthread_create(&th, 0, t, &q);
  q = 2;
  pthread_join(th, 0);
  return 0;
}
