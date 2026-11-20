#include <assert.h>
#include <pthread.h>

_Bool __VERIFIER_nondet_bool(void);

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
unsigned value;
_Bool dec_flag;

void *thr(void *arg)
{
  if(__VERIFIER_nondet_bool())
  {
    unsigned v;
    pthread_mutex_lock(&m);
    if(value == 0u - 1)
    {
      pthread_mutex_unlock(&m);
      return 0;
    }
    v = value;
    value = v + 1;
    pthread_mutex_unlock(&m);
    // "value never decreases while dec_flag is 0", and "dec_flag never
    // becomes 0", which each decrement's setting of the flag keeps
    pthread_mutex_lock(&m);
    assert(dec_flag || value > v);
    pthread_mutex_unlock(&m);
  }
  else
  {
    pthread_mutex_lock(&m);
    if(value != 0)
    {
      dec_flag = 1;
      value = value - 1;
    }
    pthread_mutex_unlock(&m);
  }
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
