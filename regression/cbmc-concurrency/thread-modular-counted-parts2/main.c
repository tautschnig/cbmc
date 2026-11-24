#include <assert.h>
#include <pthread.h>

// as thread-modular-counted-parts1, but a thread writes the first element
// of the next cell, another thread's
int memory[9];
int next_alloc_idx = 1;
int top;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void __VERIFIER_atomic_index_malloc(int *curr_alloc_idx)
{
  if(next_alloc_idx + 1 > 8)
    *curr_alloc_idx = 0;
  else
  {
    *curr_alloc_idx = next_alloc_idx;
    next_alloc_idx += 2;
  }
}

void *thr(void *arg)
{
  int cell;
  __VERIFIER_atomic_index_malloc(&cell);
  if(cell == 0)
    return 0;
  memory[cell] = 10;
  pthread_mutex_lock(&m);
  memory[cell + 2] = top;
  top = cell;
  pthread_mutex_unlock(&m);
  assert(memory[cell] == 10);
  return 0;
}

int main()
{
  pthread_t t;
  for(int i = 0; i < 3; i++)
    pthread_create(&t, 0, thr, 0);
  return 0;
}
