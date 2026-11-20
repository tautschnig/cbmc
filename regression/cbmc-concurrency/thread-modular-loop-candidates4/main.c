#include <assert.h>
#include <pthread.h>

_Bool __VERIFIER_nondet_bool(void);

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
_Bool flag;

void set(void)
{
  pthread_mutex_lock(&m);
  flag = 1;
  pthread_mutex_unlock(&m);
}

void check(void)
{
  pthread_mutex_lock(&m);
  if(flag)
    assert(!flag);
  pthread_mutex_unlock(&m);
}

void *thr(void *arg)
{
  for(unsigned i = 0;; i++)
  {
    if(__VERIFIER_nondet_bool())
      set();
    else
      check();
  }
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
