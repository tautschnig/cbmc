#include <sys/types.h>

#include <stdlib.h>

ssize_t __read_chk(int fd, void *buffer, size_t size, size_t length);

// as glibc's fortified inline read, which the linker renames to
// read$link1 in the second translation unit
static ssize_t read(int fd, void *buffer, size_t size)
{
  return __read_chk(fd, buffer, size, (size_t)1);
}

// Large: one byte per iteration until a short read.
char *slurp1(int fd, size_t *length)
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
