void c(int *p, int q);

void f(void)
{
  __attribute__((cleanup(c))) int x;
}
