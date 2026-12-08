#include <assert.h>

struct with_arrays_of_unknown_size
{
  int length;
  int (*rows)[];
  char data[];
};

void entry_function(struct with_arrays_of_unknown_size *s)
{
  assert(s->rows == 0);
  assert(s->length == 0);
}
