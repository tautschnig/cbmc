// a tentative definition (C11 6.9.2), which gcc -fcommon makes a common symbol
char foo[8];

char *large_foo(void)
{
  return foo;
}
