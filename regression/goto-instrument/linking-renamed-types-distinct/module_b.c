struct X
{
  int a;
  int b;
};

struct Y
{
  struct X *x;
};

int get_b(struct Y *y)
{
  return y->x->b;
}
