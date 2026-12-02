// A function pointer placed in the .init_array section runs before main,
// like a constructor (ELF gABI, glibc's _dl_init/__libc_csu_init). CBMC
// keeps the section attribute but never calls the function, so the
// analysis does not see the thread it creates. The thread writes x while
// main writes x.
#include <pthread.h>
int x;
pthread_t t;
void *worker(void *arg)
{
  x = 1;
  return 0;
}
static void start(void)
{
  pthread_create(&t, 0, worker, 0);
}
static void (*init_fp)(void)
  __attribute__((section(".init_array"), used)) = start;
int main()
{
  x = 2;
  pthread_join(t, 0);
  return 0;
}
