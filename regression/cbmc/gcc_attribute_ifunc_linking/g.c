static int impl(int x)
{
  return x + 2;
}

static void *resolve(void)
{
  return impl;
}

#ifdef __GNUC__
int g(int) __attribute__((ifunc("resolve")));
#else
int g(int x)
{
  return ((int (*)(int))resolve())(x);
}
#endif
