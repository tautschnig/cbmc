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
  int x;
};

int get_x(struct H *h)
{
  return h->u.s->x;
}
