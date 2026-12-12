// The size gating of an S1 candidate computes the loop's bound; the loop
// calls a function without a prototype whose definition has an int
// parameter for a pointer argument (undefined behaviour, which compilers
// accept), as canna's catdic calls its Message. The loop bound analysis
// inlines the loop-free callee.
#include <unistd.h>

void note();

int notes;

// S1: the reply, one byte per system call
static void reply(int client, const char *buf, size_t length)
{
  for(size_t i = 0; i < length; ++i)
  {
    if(buf[i] == '\n')
      note("newline at %p", buf + i);
    write(client, buf + i, 1);
  }
}

void note(what, where) char *what;
int where;
{
  notes++;
}

int main(void)
{
  char buf[4096];
  ssize_t length = read(0, buf, sizeof(buf));
  if(length > 0)
    reply(1, buf, (size_t)length);
  return 0;
}
