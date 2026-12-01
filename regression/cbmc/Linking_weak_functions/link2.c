int weak_strong(void)
{
  return 2;
}
int weak_strong_weak(void)
{
  return 2;
}
__attribute__((weak)) int strong_weak(void)
{
  return 2;
}
__attribute__((weak)) int weak_weak(void)
{
  return 2;
}
__attribute__((weak)) int weak_weak_other_type(long x)
{
  return 2;
}
int weak_declaration(void);
int call_weak_declaration(void)
{
  return weak_declaration();
}
__attribute__((weak)) int declaration_weak(void)
{
  return 2;
}
int weak_alias_strong(void)
{
  return 2;
}
