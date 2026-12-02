// A constructor with glibc's (argc, argv, envp) parameters creates the
// thread; CBMC only calls constructors without parameters.
#include <pthread.h>
int x;
pthread_t t;
void *f(void *arg)
{
  x = 1;
  return 0;
}
__attribute__((constructor)) static void
start(int argc, char **argv, char **envp)
{
  pthread_create(&t, 0, f, 0);
}
int main()
{
  x = 2;
  pthread_join(t, 0);
  return 0;
}
