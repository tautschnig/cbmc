static int impl(int x)
{
  return x + 1;
}

static void *resolve(void)
{
  return impl;
}

#ifdef __GNUC__
int f(int) __attribute__((ifunc("resolve")));
#else
int f(int x)
{
  return ((int (*)(int))resolve())(x);
}
#endif
