#include <assert.h>

// struct S is complete where the anonymous union in struct H is declared, and
// incomplete there in module_struct.c. The C front-end names the anonymous union
// after its body, which includes the body of struct S as far as it is known,
// so that the union gets a different name in each file, and so does the
// member type of struct H.
struct S
{
  int x;
};

struct H
{
  union
  {
    struct S *s;
    int i;
  } u;
};

int get_x(struct H *h);

int main(void)
{
  struct S s = {42};
  struct H h = {{&s}};
  assert(get_x(&h) == 42);
  return 0;
}
