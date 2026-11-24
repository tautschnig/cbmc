typedef int T;

struct S
{
  long x;
};

struct R
{
  struct S *s;
};

T module_get(struct R *r)
{
  return (T)r->s->x;
}
