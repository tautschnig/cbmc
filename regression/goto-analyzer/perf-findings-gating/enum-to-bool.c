// The size gating of an S1 candidate computes the loop's bound; the loop
// converts an enumeration to a truth value in an inlined callee, as
// systemd's dev_console_colors_enabled does (a bool function that returns
// an enumeration).
#include <stdbool.h>
#include <unistd.h>

enum mode
{
  RAW,
  COOKED
};

static bool cooked(enum mode m)
{
  return m;
}

// S1: the reply, one byte per system call
static void reply(int client, const char *buf, size_t length, enum mode m)
{
  for(size_t i = 0; i < length; ++i)
  {
    if(cooked(m) && buf[i] == '\n')
      write(client, "\r", 1);
    write(client, buf + i, 1);
  }
}

int main(void)
{
  char buf[4096];
  ssize_t length = read(0, buf, sizeof(buf));
  if(length > 0)
    reply(1, buf, (size_t)length, COOKED);
  return 0;
}
