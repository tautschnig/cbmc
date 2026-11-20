#include <assert.h>

// The harness of --loop-invariant-candidates (without --dfcc) is the
// program's entry: it starts in the program's initial state, x == 5.
int x = 5;

int main()
{
  while(x < 10)
    x++;
  assert(x == 10);
}
