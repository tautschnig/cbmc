#include <pthread.h>

struct s
{
  pthread_mutex_t m;
  int a;
  int b[2];
} S;

void *t(void *arg)
{
  pthread_mutex_lock(&S.m);
  S.a = S.a + 1;
  pthread_mutex_unlock(&S.m);
  S.b[1] = 2;
  return 0;
}

int main()
{
  pthread_t a;
  pthread_mutex_init(&S.m, 0);
  pthread_create(&a, 0, t, 0);
  S.b[0] = 1;
  pthread_mutex_lock(&S.m);
  S.a = S.a + 1;
  pthread_mutex_unlock(&S.m);
  return 0;
}
