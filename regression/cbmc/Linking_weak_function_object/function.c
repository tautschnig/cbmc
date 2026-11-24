#ifdef __GNUC__
// a weak definition, which a definition of an object overrides
__attribute__((weak)) void foo(void)
{
}
#else
void foo(void);
#endif

// only declared
void bar(void);

void *foo_function_address(void)
{
  return (void *)foo;
}

void *bar_function_address(void)
{
  return (void *)&bar;
}

void call_foo(void)
{
  foo();
}
