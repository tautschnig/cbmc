// The race (with cbmc --no-assumptions, "ignore user assumptions"): the
// option removes the thread's __VERIFIER_assume(0), so the thread's write
// of x runs in parallel with main's write of x. The static analysis runs
// before the assumptions are removed and ends the thread's path at the
// assumption, so it proves race freedom for a program that cbmc then
// checks without the assumption.
#include <pthread.h>

extern void __VERIFIER_assume(int);

int x;

void *t(void *arg)
{
  __VERIFIER_assume(0);
  x = 1;
  return 0;
}

int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  x = 2;
  return 0;
}
