__attribute__((weak)) int weak_strong(void)
{
  return 1;
}
__attribute__((weak)) int weak_strong_weak(void)
{
  return 1;
}
int strong_weak(void)
{
  return 1;
}
__attribute__((weak)) int weak_weak(void)
{
  return 1;
}
__attribute__((weak)) int weak_weak_other_type(int x)
{
  return x;
}
__attribute__((weak)) int weak_declaration(void)
{
  return 1;
}
int declaration_weak(void);
int call_declaration_weak(void)
{
  return declaration_weak();
}
static int alias_target(void)
{
  return 1;
}
int weak_alias_strong(void) __attribute__((weak, alias("alias_target")));
