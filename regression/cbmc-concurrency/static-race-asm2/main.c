// set_x is defined by top-level assembly (x86-64): it writes x. main
// writes x too.
#include <pthread.h>
int x;
void set_x(void);
__asm__(
  ".text\n.globl set_x\n.type set_x,@function\nset_x:\n movl $1, x(%rip)\n "
  "ret\n");
void *t(void *arg)
{
  set_x();
  return 0;
}
int main()
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  x = 2;
  pthread_join(h, 0);
  return 0;
}
