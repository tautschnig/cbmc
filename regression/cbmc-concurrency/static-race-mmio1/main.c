// The race (in CBMC's semantics): the program defines CBMC's memory-mapped
// I/O hook __CPROVER_mm_io_w. process_goto_program (mm_io, after the static
// analysis) inserts a call of it before every assignment through a pointer,
// in every function and thread. main and t each store through a pointer to
// their own local, so both call the hook, which increments the global
// `count` without a lock. The static analysis never sees these calls.
#include <pthread.h>

int count;

void __CPROVER_mm_io_w(void *address, unsigned size, unsigned value)
{
  count = count + 1;
}

void *t(void *arg)
{
  int x;
  int *p = &x;
  *p = 1;
  return 0;
}

int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  int y;
  int *q = &y;
  *q = 2;
  return 0;
}
