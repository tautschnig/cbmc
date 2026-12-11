#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>

void parse_setting(const char *line);

// a configuration file read one byte at a time
void load_config(const char *path)
{
  char line[256];
  size_t used = 0;
  char c;
  int fd = open(path, O_RDONLY);
  if(fd < 0)
    return;
  while(read(fd, &c, 1) == 1)
  {
    if(c == '\n' || used + 1 == sizeof line)
    {
      line[used] = 0;
      parse_setting(line);
      used = 0;
    }
    else
      line[used++] = c;
  }
  close(fd);
}
