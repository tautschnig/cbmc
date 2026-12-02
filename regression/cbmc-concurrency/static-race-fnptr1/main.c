// The thread calls g through a pointer of the non-prototype type void (*)()
// (well-defined before C23: the promoted arguments match g's parameters);
// g writes x, as main does.
#include <pthread.h>
int x;
void g(int a, int b)
{
  x = a + b;
}
void (*fp)() = g;
void *f(void *arg)
{
  fp(1, 2);
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  x = 2;
  pthread_join(t, 0);
  return 0;
}
