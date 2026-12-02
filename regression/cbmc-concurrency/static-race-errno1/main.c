// main publishes the address of its errno; the thread writes it while main
// writes its own errno.
#include <errno.h>
#include <pthread.h>
int *volatile pe;
void *f(void *a)
{
  int *p = pe;
  if(p)
    *p = 5;
  return 0;
}
int main()
{
  pthread_t t;
  pe = &errno;
  pthread_create(&t, 0, f, 0);
  errno = 1;
  return 0;
}
