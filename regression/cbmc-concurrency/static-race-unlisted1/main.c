// pthread_once runs init in t; main writes x unprotected (check only).
#include <pthread.h>
int x;
pthread_once_t once = PTHREAD_ONCE_INIT;
void init(void)
{
  x = 1;
}
void *t(void *arg)
{
  pthread_once(&once, init);
  return 0;
}
int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  x = 2;
  return 0;
}
