// a zero-length array (a GNU C extension), as often used to declare symbols
// that the linker defines
extern char foo[0];

char *zero_foo(void)
{
  return foo;
}
