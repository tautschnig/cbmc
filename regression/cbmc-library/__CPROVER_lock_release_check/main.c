#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int balance;

_Bool balance_invariant(void)
{
  return balance >= 0;
}

void *deposit(void *arg)
{
  pthread_mutex_lock(&m);
  if(balance < 1000)
    balance += 10;
  pthread_mutex_unlock(&m);
  return 0;
}

void *withdraw(void *arg)
{
  pthread_mutex_lock(&m);
  if(balance >= 5)
    balance -= 5;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  __CPROVER_lock_invariant(&m, balance_invariant, &balance, sizeof(balance));
  pthread_t t1, t2;
  pthread_create(&t1, 0, deposit, 0);
  pthread_create(&t2, 0, withdraw, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  assert(balance >= 0);
  return 0;
}
