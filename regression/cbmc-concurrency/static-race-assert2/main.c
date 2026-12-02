// race on the variable stderr: t assigns it while main calls glibc's
// __assert_fail through a pointer; __assert_fail prints the message with
// __fxprintf(NULL, ...), which reads stderr (stdio-common/fxprintf.c).
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
int c;
void *t(void *a)
{
  stderr = stdout;
  return 0;
}
int main(void)
{
  void (*fail)(const char *, const char *, unsigned int, const char *) =
    __assert_fail;
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  if(c)
    fail("c == 0", "p07-assert-fail-fnptr.c", 20, "main");
  return 0;
}
