#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// Large: the loop reads one byte per iteration until read() returns less
// than one byte (the end of the input), and the block grows by one byte.
char *slurp_bytes(int fd, size_t *length)
{
  char *data = NULL;
  size_t size = 0;
  char c;
  while(read(fd, &c, 1) == 1)
  {
    data = realloc(data, size + 1);
    data[size++] = c;
  }
  *length = size;
  return data;
}

// Large: the same with fread() of one item per iteration.
int *slurp_values(FILE *in, size_t *length)
{
  int *values = NULL;
  size_t count = 0;
  int value;
  while(fread(&value, sizeof value, 1, in) == 1)
  {
    values = realloc(values, (count + 1) * sizeof *values);
    values[count++] = value;
  }
  *length = count;
  return values;
}
