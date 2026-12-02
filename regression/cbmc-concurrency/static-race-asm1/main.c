// The thread stores to x with inline assembly; CBMC's remove_asm drops
// asm text it does not know. Both threads write x.
#include <pthread.h>
int x;
void *f(void *arg)
{
  __asm__ volatile("movl $1, %0" : "=m"(x));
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
