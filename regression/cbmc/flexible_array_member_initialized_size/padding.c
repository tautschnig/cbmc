#include <assert.h>

// The flexible array member is followed by padding: y is at offset 5, and
// sizeof(struct padded) is 8.
struct padded
{
  int x;
  char c;
  char y[];
};

struct padded b = {1, 'a', {1, 2, 3, 4, 5}};

int main(void)
{
  assert(sizeof(b) == sizeof(struct padded));
  // as GCC allocates the object: the size of the struct and the elements
  assert(__CPROVER_OBJECT_SIZE(&b) == sizeof(struct padded) + 5 * sizeof(char));
  assert(b.c == 'a');
  assert(b.y[4] == 5);
  char *q = b.y;
  assert(q[4] == 5);
  return 0;
}
