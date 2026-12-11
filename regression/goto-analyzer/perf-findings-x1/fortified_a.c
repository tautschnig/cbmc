#include <fcntl.h>
#include <unistd.h>

// a fortified inline definition of open, as glibc's fcntl2.h has
extern __inline __attribute__((__gnu_inline__, __always_inline__)) int
open(const char *path, int flags, ...)
{
  return __open_2(path, flags);
}

int count_a(int n)
{
  int open_files = 0;
  for(int i = 0; i < n; i++)
  {
    int fd = open("/etc/hostname", O_RDONLY);
    if(fd >= 0)
    {
      open_files++;
      close(fd);
    }
  }
  return open_files;
}
