#ifdef __GNUC__
// of two weak definitions, the linker keeps the one linked first
__attribute__((weak))
#endif
int foo = 42;
int bar;

int *foo_object_address(void)
{
  return &foo;
}

int *bar_object_address(void)
{
  return &bar;
}
