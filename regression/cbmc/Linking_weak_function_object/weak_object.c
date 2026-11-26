__attribute__((weak)) int foo = 42;
int bar;

int *foo_object_address(void)
{
  return &foo;
}

int *bar_object_address(void)
{
  return &bar;
}
