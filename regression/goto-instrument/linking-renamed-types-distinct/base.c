struct X
{
  int a;
};

struct Y
{
  struct X *x;
};

int base_get(void)
{
  struct X x = {1};
  struct Y y = {&x};
  return y.x->a;
}
