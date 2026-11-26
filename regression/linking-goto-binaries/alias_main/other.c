#include <assert.h>

int run(int argc, char *argv[])
{
  // as for main, argv[argc] is a null pointer
  assert(argv[argc] == 0);
  return 0;
}
