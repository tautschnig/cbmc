#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int next = 1;
int memory[9];

void *thr(void *arg)
{
  int mine;
  pthread_mutex_lock(&m);
  if(next < 1 || next > 7)
  {
    pthread_mutex_unlock(&m);
    return 0;
  }
  // the counter hands out memory[mine] and memory[mine + 1]
  mine = next;
  next = next + 2;
  pthread_mutex_unlock(&m);
  memory[mine] = 1;
  memory[mine + 1] = 2;
  assert(memory[mine] == 1);
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
