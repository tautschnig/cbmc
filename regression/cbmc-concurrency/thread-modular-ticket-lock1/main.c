#include <pthread.h>
extern void abort(void);
void assume_abort_if_not(int cond)
{
  if(!cond)
    abort();
}
extern int __VERIFIER_nondet_int(void);
void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);
volatile unsigned s = 0;
volatile unsigned t = 0;
void __VERIFIER_atomic_fetch_and_inc(unsigned *l)
{
  assume_abort_if_not(t != -1);
  *l = t;
  t = t + 1;
}
unsigned c = 0;
void *thr1(void *arg)
{
  unsigned l;
  __VERIFIER_atomic_fetch_and_inc(&l);
  __VERIFIER_atomic_begin();
  while(l != s)
  {
  }
  __VERIFIER_atomic_end();
  c = 1;
  __CPROVER_assert(c == 1, "mutual exclusion");
  c = 0;
  __VERIFIER_atomic_begin();
  s++;
  __VERIFIER_atomic_end();
  return 0;
}
int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr1, 0);
  thr1(0);
  return 0;
}
