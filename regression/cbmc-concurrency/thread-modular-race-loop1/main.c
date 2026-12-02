#include <pthread.h>
int g;
void *thr(void *arg)
{
  g = g + 1;
  return 0;
}
int main()
{
  pthread_t t;
  for(int i = 0; i < 2; i++)
    pthread_create(&t, 0, thr, 0);
  return 0;
}
