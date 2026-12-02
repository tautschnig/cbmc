#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int i = 1, j = 1;

void *t1(void *arg)
{
  for(int k = 0; k < 3; k++)
  {
    pthread_mutex_lock(&m);
    i = i + j;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

void *t2(void *arg)
{
  for(int k = 0; k < 3; k++)
  {
    pthread_mutex_lock(&m);
    j = j + i;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

int main()
{
  pthread_t a, b;
  pthread_create(&a, 0, t1, 0);
  pthread_create(&b, 0, t2, 0);
  return 0;
}
