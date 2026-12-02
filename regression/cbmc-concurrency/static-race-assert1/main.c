// Race: a failing assert() calls __assert_fail, which reads the stderr
// variable (glibc writes the message via stderr). The thread reassigns the
// stderr variable concurrently. The summary of __assert_fail does not read
// stderr, unlike perror/printf (round-1 fix added those but not __assert_fail).
#include <assert.h>
#include <pthread.h>
#include <stdio.h>

void *t(void *arg)
{
  (void)arg;
  // (writes the stderr variable)
  stderr = stdin;
  return 0;
}

int main(void)
{
  pthread_t th;
  pthread_create(&th, 0, t, 0);
  int x = 0;
  // (fails: calls __assert_fail, which reads stderr)
  assert(x != 0);
  pthread_join(th, 0);
  return 0;
}
