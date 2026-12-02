// race on x under --round-to-zero (or --round-to-minus-inf): 0.1 + 0.2
// rounds down to the double 0.3 there, so main's assumption holds, main
// continues and writes x while t writes x. The analysis folds the
// condition with round-to-nearest (0.30000000000000004 != 0.3), takes the
// assumption as assume(false) and ends main's path.
#include <pthread.h>
int x;
void *t(void *a)
{
  x = 1;
  return 0;
}
int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  __CPROVER_assume(0.1 + 0.2 == 0.3);
  x = 2;
  return 0;
}
