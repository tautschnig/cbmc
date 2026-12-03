#include <pthread.h>
#include <stdio.h>

void *thread(void *arg)
{
  fprintf(stderr, "thread\n");
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  fputs("main\n", stderr);
  return 0;
}
