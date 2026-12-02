#include <pthread.h>
#include <stdlib.h>

pthread_mutex_t *m;
int x;

void *t(void *arg)
{
  pthread_mutex_lock(m);
  x = x + 1;
  pthread_mutex_unlock(m);
  return 0;
}

int main()
{
  pthread_t a;
  m = malloc(sizeof(pthread_mutex_t));
  if(m == 0)
    return 0;
  pthread_mutex_init(m, 0);
  pthread_create(&a, 0, t, 0);
  pthread_mutex_lock(m);
  x = x + 1;
  pthread_mutex_unlock(m);
  return 0;
}
