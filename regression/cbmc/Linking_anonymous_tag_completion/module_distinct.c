struct S;

struct H
{
  union
  {
    struct S *s;
    int i;
  } u;
};

struct S
{
  char c[3];
};

int other(void)
{
  struct S s = {{1, 2, 3}};
  struct H h = {{&s}};
  return h.u.s->c[2];
}
