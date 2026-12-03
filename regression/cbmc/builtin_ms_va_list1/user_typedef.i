// GCC has no __builtin_ms_va_list for AArch64, and code may declare it, as
// shim's include/system/stdarg.h does
typedef __builtin_va_list __builtin_ms_va_list;
typedef __builtin_va_list ms_va_list;

__builtin_ms_va_list ap;

int main(void)
{
  __CPROVER_assert(
    sizeof(ap) == sizeof(__builtin_va_list), "the type of the typedef");
  return 0;
}
