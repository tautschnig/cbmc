#include <string.h>
#include <unistd.h>

struct write_error
{
  ssize_t result;
  write_error(ssize_t r) : result(r)
  {
  }
};

// Throws on a failed write, as libcdio++'s possible_throw_device_exception
// does on a failed driver operation.
static void check(ssize_t written)
{
  if(written < 0)
    throw write_error(written);
}

// S1: the reply, one byte per system call
static void reply(int client, const char *buf, size_t length)
{
  for(size_t i = 0; i < length; ++i)
    check(write(client, buf + i, 1));
}

// F2: strlen of a string the loop does not modify, per iteration, in a
// function that throws
static size_t line_length(const char *line)
{
  for(size_t i = 0; i < strlen(line); ++i)
  {
    if(line[i] == '\n')
      return i;
  }
  throw write_error(-1);
}

int main()
{
  char buf[4096];
  ssize_t length = read(0, buf, sizeof(buf) - 1);
  if(length > 0)
  {
    buf[length] = 0;
    reply(1, buf, (size_t)length);
    return (int)line_length(buf);
  }
  return 0;
}
