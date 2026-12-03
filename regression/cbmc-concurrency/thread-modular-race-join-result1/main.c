#include <pthread.h>
int buf[4];
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
void *reader(void *arg)
{
  pthread_mutex_lock(&m);
  int x = buf[0];
  pthread_mutex_unlock(&m);
  return 0;
}
void *get(void *arg)
{
  return buf;
}
int main()
{
  pthread_t r, t;
  void *res = 0;
  pthread_create(&r, 0, reader, 0);
  pthread_create(&t, 0, get, 0);
  pthread_join(t, &res);
  int *b = res;
  if(b)
    b[0] = 1;
  pthread_join(r, 0);
  return 0;
}
