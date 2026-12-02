// main calls exit() while the thread runs; exit() runs the destructor d
// (GCC attribute) in main, which writes x as the thread does. CBMC's exit
// model is assume(0), so d is reached only after main returns.
#include <pthread.h>
#include <stdlib.h>
int x;
__attribute__((destructor)) void d(void)
{
  x = 1;
}
void *f(void *arg)
{
  x = 2;
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
#ifdef NATIVE
  usleep(100000); // (the thread writes first, for ThreadSanitizer)
#endif
  exit(0);
}
