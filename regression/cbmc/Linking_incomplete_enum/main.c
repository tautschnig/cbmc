#include <assert.h>

enum E
{
  A = 1,
  B = 2
};

enum E x = A;

enum E *addr(void);
int is_set(const enum E *p);

int main(void)
{
  enum E *p = addr();
  assert(p == &x);
  assert(*p == A);
  assert(is_set(p));
  return 0;
}
