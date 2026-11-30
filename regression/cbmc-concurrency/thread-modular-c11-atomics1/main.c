#include <pthread.h>
#include <stdatomic.h>

// C11 atomics are builtins whose atomic sections have no source location
atomic_uint n;

void *thr(void *arg)
{
  atomic_fetch_add(&n, 1);
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  unsigned m = atomic_load(&n);
  (void)m;
  return 0;
}
