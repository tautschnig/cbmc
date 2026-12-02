// The race (relies on undefined behaviour, POSIX: referencing a destroyed
// mutex): main destroys m before it creates the threads. On glibc,
// pthread_mutex_destroy sets the mutex kind to -1 and pthread_mutex_lock
// then returns EINVAL without locking, so both threads increment x at
// once. The analysis exempts main's destruction before any thread
// creation from making the lock unreliable and counts both locks.
#include <pthread.h>
#include <stdio.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int x;
int r1, r2;

void *t1(void *arg)
{
  r1 = pthread_mutex_lock(&m);
  x = x + 1;
  pthread_mutex_unlock(&m);
  return 0;
}

void *t2(void *arg)
{
  r2 = pthread_mutex_lock(&m);
  x = x + 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main(void)
{
  pthread_t a, b;
  pthread_mutex_destroy(&m);
  pthread_create(&a, 0, t1, 0);
  pthread_create(&b, 0, t2, 0);
  pthread_join(a, 0);
  pthread_join(b, 0);
  printf("lock results %d %d\n", r1, r2);
  return 0;
}
