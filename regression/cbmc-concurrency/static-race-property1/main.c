// The lost property: memcpy with overlapping source and destination
// (undefined behaviour, C11 7.24.2.1p2). Without --static-race-check, cbmc
// reports the precondition of its memcpy model "memcpy src/dst overlap" as
// FAILURE (also with --no-standard-checks). The program is race-free;
// with --static-race-check the analysis finds "no other properties" and
// ends with VERIFICATION SUCCESSFUL.
#include <pthread.h>
#include <string.h>

char buf[8];
int y;

void *t(void *arg)
{
  y = 1;
  return 0;
}

int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  pthread_join(h, 0);
  memcpy(buf + 1, buf, 4);
  return y;
}
