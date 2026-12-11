#include <fcntl.h>
#include <unistd.h>

// a byte-wise copy of a file: a read and a write system call per byte
int copy_bytes(const char *from, const char *to)
{
  int in = open(from, O_RDONLY);
  int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  char c;
  if(in < 0 || out < 0)
    return -1;
  while(read(in, &c, 1) == 1)
    write(out, &c, 1);
  close(in);
  close(out);
  return 0;
}

// the same with a buffer: not a candidate
int copy_buffered(const char *from, const char *to)
{
  int in = open(from, O_RDONLY);
  int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  char buffer[65536];
  ssize_t n;
  if(in < 0 || out < 0)
    return -1;
  while((n = read(in, buffer, sizeof buffer)) > 0)
    write(out, buffer, (size_t)n);
  close(in);
  close(out);
  return 0;
}

int main(int argc, char *argv[])
{
  if(argc < 3)
    return 1;
  copy_bytes(argv[1], argv[2]);
  copy_buffered(argv[1], argv[2]);
  return 0;
}
