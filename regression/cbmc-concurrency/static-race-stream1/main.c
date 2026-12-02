// glibc's stdout is a variable that the program may assign (glibc manual,
// "Standard Streams"), and puts/printf read it to find their stream. The
// table's puts reads only its string. The thread assigns stdout while
// main's puts reads it, without synchronisation.
#include <pthread.h>
#include <stdio.h>
void *f(void *arg)
{
  stdout = stderr;
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  puts("main: which stream?");
  pthread_join(t, 0);
  return 0;
}
