#ifndef __GNUC__
int __builtin_popcountl(unsigned long);
#endif

int main(void)
{
  int minus_one = -1;
  // the argument is converted to unsigned long
  __CPROVER_assert(
    __builtin_popcountl(minus_one) == 8 * sizeof(long), "all bits set");
  __CPROVER_assert(__builtin_popcountl(5ul) == 2, "two bits set");
  return 0;
}
