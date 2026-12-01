void (*c)(int *);

void f(void)
{
  __attribute__((cleanup(c))) int x;
}
