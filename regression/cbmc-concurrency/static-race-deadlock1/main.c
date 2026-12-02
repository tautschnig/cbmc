// The lost property: --deadlock-check asks for the global-deadlock
// property of the library's blocking functions. The program is race-free
// (every access of x holds m, and main's is also after the join) but
// deadlocks: main holds m while it joins t, and t waits for m. The option
// is a configuration option (config.ansi_c.deadlock_check), not an entry of
// optionst, so check_options does not see it and the early end drops the
// deadlock property.
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int x;

void *t(void *arg)
{
  pthread_mutex_lock(&m);
  x = 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main(void)
{
  pthread_t h;
  pthread_mutex_lock(&m);
  pthread_create(&h, 0, t, 0);
  pthread_join(h, 0);
  x = 2;
  pthread_mutex_unlock(&m);
  return 0;
}
