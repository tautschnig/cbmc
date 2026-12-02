// The constructor attribute in C23 syntax, [[gnu::constructor]] (GCC
// accepts it in its default C mode). CBMC's scanner skips [[...]] and
// records only cleanup, ifunc, interrupt and signal, so start is never
// called and the analysis does not see the thread it creates before main.
// The thread writes x while main writes x.
#include <pthread.h>
int x;
pthread_t t;
void *worker(void *arg)
{
  x = 1;
  return 0;
}

[[gnu::constructor]] static void start(void)
{
  pthread_create(&t, 0, worker, 0);
}
int main()
{
  x = 2;
  pthread_join(t, 0);
  return 0;
}
