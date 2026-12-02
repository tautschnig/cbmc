// Both threads call rand_r on one seed. rand_r writes *seed (POSIX: the
// state is in the object that seed points to); CBMC's model only reads it.
#include <pthread.h>
#include <stdlib.h>
unsigned seed = 1;
int r1, r2;
void *f(void *arg)
{
  r1 = rand_r(&seed);
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  r2 = rand_r(&seed);
  pthread_join(t, 0);
  return 0;
}
