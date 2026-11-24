static int impl(int x)
{
  return x;
}

#ifdef UNDEFINED_RESOLVER
static void *resolve(void);
#elif defined(NOT_A_POINTER)
static int resolve(void)
{
  return 0;
}
#else
static void *resolve(void)
{
  return impl;
}
#endif

#ifdef VARIADIC
int f(int, ...) __attribute__((ifunc("resolve")));
#elif defined(OBJECT)
int f __attribute__((ifunc("resolve")));
#else
int f(int) __attribute__((ifunc("resolve")));
#endif

#ifdef WITH_BODY
int f(int x)
{
  return x;
}
#endif

#ifdef ASM_WITHOUT_TYPE
void *g_resolver(void) __asm__("g");
void *g_resolver(void)
{
  return impl;
}
__asm__(".type g, %gnu_indirect_function");
#endif

int main(void)
{
  return 0;
}
