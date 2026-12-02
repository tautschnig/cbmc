// Race on x: main writes x through q, a pointer that it reads from the
// long member s.i through a may_alias pointer type. GCC defines that read
// (may_alias: "treated like having a character type" for C11 6.5p7), so
// there is no strict-aliasing violation. s.i holds &x, built bit by bit
// under conditions on the address (no data flow from &x), and s also
// holds a pointer to y, so the analysis takes q to point to y only.
// The front end's list of harmless attributes includes may_alias.
#include <pthread.h>
#include <stdint.h>
typedef int *__attribute__((may_alias)) aliased_int_ptr;
int x, y;
struct S
{
  int *p;
  uintptr_t i;
} s;
void *t(void *arg)
{
  x = 1;
  return 0;
}
#define B(k)                                                                   \
  if((a >> (k)) & 1)                                                           \
    v |= (uintptr_t)1 << (k);
#define B8(k)                                                                  \
  B(k) B(k + 1) B(k + 2) B(k + 3) B(k + 4) B(k + 5) B(k + 6) B(k + 7)
int main(void)
{
  pthread_t th;
  uintptr_t a = (uintptr_t)&x, v = 0;
  B8(0) B8(8) B8(16) B8(24) B8(32) B8(40) B8(48) B8(56) s.p = &y;
  s.i = v;
  pthread_create(&th, 0, t, 0);
  int *q = *(aliased_int_ptr *)&s.i;
  *q = 2;
  pthread_join(th, 0);
  return x;
}
