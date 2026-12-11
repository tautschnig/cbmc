#include <sys/types.h>

#include <stddef.h>

void handle(char c);
ssize_t __read_chk(int fd, void *buffer, size_t size, size_t length);

// as glibc's fortified inline read, which goto-cc's linker renames to
// read$link<n> in all but one translation unit
static ssize_t read(int fd, void *buffer, size_t size)
{
  return __read_chk(fd, buffer, size, (size_t)2);
}

// a descriptor read one byte at a time
void scan_2(int fd)
{
  char c;
  while(read(fd, &c, 1) == 1)
    handle(c);
}
