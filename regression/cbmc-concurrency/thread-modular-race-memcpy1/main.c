#include <pthread.h>
#include <string.h>
int g[4];
int src[4];
void *thr(void *arg)
{
  int *p = g;
  memcpy(p, src, sizeof(g));
  return 0;
}
int main()
{
  pthread_t a, b;
  pthread_create(&a, 0, thr, 0);
  pthread_create(&b, 0, thr, 0);
  return 0;
}
