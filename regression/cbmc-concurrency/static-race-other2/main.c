// The lost property: main calls through a function pointer that may be
// null. CBMC's function-pointer removal (after the static analysis)
// adds the property "dereferenced function pointer must be f", also with
// --no-standard-checks, and it fails here. The program is race-free; with
// --static-race-check the analysis finds "no other properties" (the
// property does not exist yet) and ends with VERIFICATION SUCCESSFUL.
#include <pthread.h>

int y;
int c;

void f(void)
{
  y = 2;
}

void (*fp)(void);

void *t(void *arg)
{
  return 0;
}

int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  pthread_join(h, 0);
  if(c)
    fp = f;
  fp();
  return y;
}
