#include <string.h>

static int is_x(char c)
{
  return c == 'x';
}

static void clear_first(char *buffer)
{
  buffer[0] = 0;
}

int (*classify)(char) = is_x;
void (*modify)(char *) = clear_first;

// The call through `classify` can only call is_x, which writes nothing.
int count_x(const char *s)
{
  int n = 0;
  for(size_t i = 0; i < strlen(s); ++i)
    n += classify(s[i]);
  return n;
}

// Negative: the call through `modify` may call clear_first, which writes
// through its argument.
int count_y(char *s)
{
  int n = 0;
  for(size_t i = 0; i < strlen(s); ++i)
  {
    if(s[i] == 'y')
      ++n;
    modify(s);
  }
  return n;
}
