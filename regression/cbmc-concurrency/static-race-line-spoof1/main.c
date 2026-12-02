// A program's own pthread_mutex_lock/unlock (no-ops) located, by #line, in
// a file named like CBMC's library: is_library/is_intrinsic take them for
// the real lock operations.
#include <pthread.h>
int x;
pthread_mutex_t m;
#line 1 "<builtin-library-pthread_mutex_lock>"
int pthread_mutex_lock(pthread_mutex_t *mm)
{
  (void)mm;
  return 0;
}
int pthread_mutex_unlock(pthread_mutex_t *mm)
{
  (void)mm;
  return 0;
}
#line 13 "line-spoof.c"
void *t(void *arg)
{
  pthread_mutex_lock(&m);
  x = 1;
  pthread_mutex_unlock(&m);
  return 0;
}
int main()
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  pthread_mutex_lock(&m);
  x = 2;
  pthread_mutex_unlock(&m);
  pthread_join(h, 0);
  return 0;
}
