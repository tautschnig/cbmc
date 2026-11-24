extern char foo[];
char *large_foo(void);

int main(void)
{
  __CPROVER_assert(__CPROVER_OBJECT_SIZE(foo) == SIZE, "object size");
  __CPROVER_assert(large_foo() == foo, "one object");
  foo[SIZE - 1] = 2;
  return large_foo()[SIZE - 1] != 2;
}
