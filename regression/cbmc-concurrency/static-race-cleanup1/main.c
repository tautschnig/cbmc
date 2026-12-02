// GCC's cleanup attribute calls done(&v) when v leaves its scope; done
// writes x, as main does.
#include <pthread.h>
int x;
void done(int *p)
{
  x = *p;
}
void *f(void *arg)
{
  {
    int v __attribute__((cleanup(done))) = 1;
  }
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
