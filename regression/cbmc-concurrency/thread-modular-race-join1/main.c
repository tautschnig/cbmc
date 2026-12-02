#include <pthread.h>
int g;
void *thr(void *arg)
{
  g = 1;
  return 0;
}
int main()
{
  pthread_t a, b;
  pthread_create(&a, 0, thr, 0);
  pthread_create(&b, 0, thr, 0);
  pthread_join(a, 0);
  // b may still run
  int r = g;
  return r;
}
