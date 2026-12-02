// GNU ld defines __start_SEC and __stop_SEC for a section SEC whose name
// is a C identifier: __start_myvars[0] is the variable `a` placed there.
// CBMC takes the extern array without definition as an object of its
// own, distinct from `a`. The thread writes a while main writes
// __start_myvars[0], the same int.
#include <pthread.h>
int a __attribute__((section("myvars"), used)) = 0;
extern int __start_myvars[];
void *f(void *arg)
{
  a = 1;
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  __start_myvars[0] = 2;
  pthread_join(t, 0);
  return 0;
}
