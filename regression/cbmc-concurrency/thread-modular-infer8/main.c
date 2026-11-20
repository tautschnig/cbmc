#include <assert.h>
#include <pthread.h>

void __VERIFIER_atomic_begin(void);
void __VERIFIER_atomic_end(void);

unsigned value;

// a compare-and-swap that writes through its pointer
void __VERIFIER_atomic_CAS(unsigned *v, unsigned e, unsigned u, unsigned *r)
{
  if(*v == e)
  {
    *v = u;
    *r = 1;
  }
  else
    *r = 0;
}

void *thr(void *arg)
{
  unsigned v, vn, casret;
  do
  {
    __VERIFIER_atomic_begin();
    v = value;
    __VERIFIER_atomic_end();
    if(v == 0u - 1)
      return 0;
    vn = v + 1;
    __VERIFIER_atomic_CAS(&value, v, vn, &casret);
  } while(casret == 0);
  // "value never decreases", checked at the write through the pointer
  __VERIFIER_atomic_begin();
  assert(value > v);
  __VERIFIER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
