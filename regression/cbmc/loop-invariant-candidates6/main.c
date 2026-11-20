#include <assert.h>

int nondet_int(void);

int main()
{
  int seed = 1;
  // the invariant seed != 0, whatever the sign of seed
  while(nondet_int())
  {
    int next = nondet_int();
    if(next != 0)
      seed = next;
  }
  assert(seed != 0);
  return 0;
}
