#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>

// a passphrase from the terminal, one byte at a time
int read_secret(char *buffer, size_t size)
{
  int fd = open("/dev/tty", O_RDWR);
  size_t i = 0;
  char c;
  if(fd < 0)
    return -1;
  while(i + 1 < size && read(fd, &c, 1) == 1 && c != '\n')
    buffer[i++] = c;
  buffer[i] = 0;
  close(fd);
  return 0;
}

// echo keys typed at a terminal
void echo_keys(void)
{
  char c;
  if(!isatty(0))
    return;
  while(read(0, &c, 1) == 1)
    write(1, &c, 1);
}

// a password from standard input
int get_password(char *buffer, size_t size)
{
  size_t i = 0;
  char c;
  while(i + 1 < size && read(0, &c, 1) == 1 && c != '\n')
    buffer[i++] = c;
  buffer[i] = 0;
  return 0;
}
