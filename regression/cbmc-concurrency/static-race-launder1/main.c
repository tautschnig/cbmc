// The thread gets &x as an integer whose value is fixed by an assumption
// (no data flow from &x), and reads it back as a pointer through a union.
// Both threads write x.
#include <pthread.h>
#include <stdint.h>
extern unsigned long __VERIFIER_nondet_ulong(void);
extern void abort(void);
int x;
union pun
{
  uintptr_t i;
  int *p;
};
void *f(void *arg)
{
  union pun v;
  v.i = __VERIFIER_nondet_ulong();
  if(v.i != (uintptr_t)&x)
    abort();
  *v.p = 1;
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
