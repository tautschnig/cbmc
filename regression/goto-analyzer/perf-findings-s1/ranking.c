#include <sys/socket.h>

#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>

void handle(char c);

// standard input to standard output, one byte at a time
static void filter(void)
{
  char c;
  while(read(0, &c, 1) == 1)
    write(1, &c, 1);
}

// a file, one byte at a time
static void scan_file(const char *path)
{
  int fd = open(path, O_RDONLY);
  char c;
  if(fd < 0)
    return;
  while(read(fd, &c, 1) == 1)
    handle(c);
  close(fd);
}

// a socket, one byte at a time
static void serve(int sock)
{
  char c;
  while(recv(sock, &c, 1, 0) == 1)
    handle(c);
}

// settings, one byte at a time
static void read_settings(const char *path)
{
  int fd = open(path, O_RDONLY);
  char c;
  if(fd < 0)
    return;
  while(read(fd, &c, 1) == 1)
    handle(c);
  close(fd);
}

int main(int argc, char *argv[])
{
  if(argc < 3)
    return 1;
  read_settings(argv[2]);
  serve(socket(AF_INET, SOCK_STREAM, 0));
  filter();
  scan_file(argv[1]);
  return 0;
}
