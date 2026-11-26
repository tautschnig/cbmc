extern char foo[];
char *zero_foo(void);

int main(void)
{
  __CPROVER_assert(__CPROVER_OBJECT_SIZE(foo) == 8, "object size");
  __CPROVER_assert(zero_foo() == foo, "one object");
  foo[7] = 1;
  return zero_foo()[7] != 1;
}
