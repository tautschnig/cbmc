#include <assert.h>

struct S
{
  union
  {
    struct
    {
      int *buf;
      void (*callback)(void);
    } a;
  };
} s;

int x;

int main(void)
{
  s = (struct S){{{&x}}};
  // The flow-insensitive value sets do not resolve s.a.buf, which is accessed
  // via byte_extract once unions have been rewritten.
  s.a.buf[0] = 42;
  assert(s.a.buf[0] == 42);
  assert(x == 42);
  return 0;
}
