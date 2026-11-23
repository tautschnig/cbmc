#include <assert.h>

extern int counter;
extern int initialized;
int next(void);

int main(void)
{
  assert(counter == 41);
  assert(initialized == 1);
  assert(next() == 42);
  return 0;
}
