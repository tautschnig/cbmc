// main stores the bits of &x into the union member u.l (laundered through
// conditions, so the integer carries no target); the thread reads the
// pointer member as *&u.p, which designates u.p (C11 6.5.3.2p4) and reads
// the stored bytes as a pointer (6.5.2.3 note 95), so q == &x. values_rec
// applies the union rule only to member expressions, and the dereference
// of &u.p returns the stale {y}. The thread writes x while main writes x.
#include <pthread.h>
#include <stdint.h>
int x, y;
union U
{
  uintptr_t l;
  int *p;
} u = {.p = &y};
uintptr_t launder(uintptr_t v)
{
  uintptr_t r = 0;
  for(int k = 0; k < 64; ++k)
    if(v & ((uintptr_t)1 << k))
      r |= (uintptr_t)1 << k;
  return r;
}
void *f(void *arg)
{
  int *q = *&u.p;
  *q = 1;
  return 0;
}
int main()
{
  u.l = launder((uintptr_t)&x);
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  x = 2;
  pthread_join(t, 0);
  return 0;
}
