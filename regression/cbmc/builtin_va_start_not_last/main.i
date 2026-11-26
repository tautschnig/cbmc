// va_start always starts after the last named parameter (as in GCC and
// Clang), whatever its second argument is. In C23 mode, the <stdarg.h> of GCC
// 13 and 14 and of Clang 18 to 20 define va_start(ap, ...) as
// __builtin_va_start(ap, 0).
int zero(int n, int m, ...)
{
  __builtin_va_list ap;
  __builtin_va_start(ap, 0);
  int r = __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return r;
}

int not_last(int n, int m, ...)
{
  __builtin_va_list ap;
  __builtin_va_start(ap, n);
  int r = __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return r;
}

int main(void)
{
  __CPROVER_assert(zero(1, 2, 42) == 42, "second argument 0");
  __CPROVER_assert(not_last(1, 2, 43) == 43, "second argument not last");
  return 0;
}
