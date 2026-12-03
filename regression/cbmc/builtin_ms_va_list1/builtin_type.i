// GCC has __builtin_ms_va_list for x86-64
__builtin_ms_va_list ap;

int main(void)
{
  __CPROVER_assert(sizeof(ap) == sizeof(void *), "a pointer");
  return 0;
}
