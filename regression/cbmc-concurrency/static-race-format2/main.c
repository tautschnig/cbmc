// glibc's printf takes 'I' as a flag and 'Z' and 'w32' as length
// modifiers, so "%In", "%Zn" and "%w32n" store the count like "%n".
// check_format skips only the characters "0123456789.-+ #'*hlLqjzt$"
// before looking for 'n'. The thread's printf writes x (and z, w) while
// main reads them; the table records the variadic arguments as reads.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
int x;
size_t z;
int32_t w;
int rx, rw;
size_t rz;
void *f(void *arg)
{
  printf("abc%In\n", &x);
  printf("abcd%Zn\n", &z);
  printf("ab%w32n\n", &w);
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  rx = x;
  rz = z;
  rw = w;
  pthread_join(t, 0);
#ifdef NATIVE
  printf("main read x=%d z=%zu w=%d\n", rx, rz, rw);
#endif
  return 0;
}
