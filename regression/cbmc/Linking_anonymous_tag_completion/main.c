#include <assert.h>

// struct S is complete where the anonymous union in struct H is declared, and
// incomplete there in module.c. The C front-end names the anonymous union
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

// The name of this anonymous struct is the same in both files, as both
// complete struct S before it.
typedef struct
{
  int (*f)(struct H *);
} A;

int get(const A *a, struct H *h);
int get_x(struct H *h);

static int f1(struct H *h)
{
  return h->u.s->x;
}

int main(void)
{
  struct S s = {42};
  struct H h = {{&s}};
  A a = {f1};
  assert(get(&a, &h) == 42);
  assert(get_x(&h) == 42);
  return 0;
}
