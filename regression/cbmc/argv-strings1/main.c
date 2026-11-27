#include <stdlib.h>
#include <string.h>

int main(int argc, char *argv[])
{
  if(argc != 3)
    return 0;
  // the program's arguments are strings, modifiable, in arrays of their own
  size_t n = strlen(argv[1]);
  argv[2][0] = 'x';
  __CPROVER_assert(argv[3] == 0, "argv[argc] is a null pointer");
  __CPROVER_assert(n < 2, "argv[1] may be long");
  __CPROVER_assert(
    !__CPROVER_same_object(argv[1], argv[2]), "the arguments are distinct");
  // (they are no dynamic objects)
  free(argv[0]);
  return 0;
}
