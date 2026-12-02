// One mutex reached through two union members: locked as u.a, unlocked as u.b.
#include <pthread.h>
union U
{
  pthread_mutex_t a;
  pthread_mutex_t b;
} u = {PTHREAD_MUTEX_INITIALIZER};
int x;
void *f(void *p)
{
  pthread_mutex_lock(&u.a);
  pthread_mutex_unlock(&u.b);
  x = x + 1;
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  pthread_mutex_lock(&u.a);
  pthread_mutex_unlock(&u.b);
  x = x + 1;
  return 0;
}
