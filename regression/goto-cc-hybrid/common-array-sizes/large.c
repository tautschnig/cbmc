char foo[8];

int main(void)
{
  __CPROVER_assert(__CPROVER_OBJECT_SIZE(foo) == 8, "object size");
  foo[7] = 1;
  return 0;
}
