// The race: main ends with pthread_exit, so the analysis ends main's path
// there and never reaches the destructor calls that CBMC's entry point
// makes after main returns. POSIX (pthread_exit: the process exits "as if
// the implementation called exit() with a zero argument" when the last
// thread ends) and glibc still run the destructor function d, which
// creates two threads that both increment x without a lock.
#include <pthread.h>

int x;

void *w(void *arg)
{
  x = x + 1;
  return 0;
}

__attribute__((destructor)) static void d(void)
{
  pthread_t a, b;
  pthread_create(&a, 0, w, 0);
  pthread_create(&b, 0, w, 0);
  pthread_join(a, 0);
  pthread_join(b, 0);
}

int main(void)
{
  pthread_exit(0);
}
