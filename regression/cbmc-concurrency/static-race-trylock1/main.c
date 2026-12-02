#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int x;

void *t(void *arg)
{
  if(pthread_mutex_trylock(&m) == 0)
  {
    x = x + 1;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

int main()
{
  pthread_t a, b;
  pthread_create(&a, 0, t, 0);
  pthread_create(&b, 0, t, 0);
  return 0;
}
