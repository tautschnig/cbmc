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

typedef struct
{
  int (*f)(struct H *);
} A;

int get(const A *a, struct H *h)
{
  return a->f(h);
}

int get_x(struct H *h)
{
  return h->u.s->x;
}
