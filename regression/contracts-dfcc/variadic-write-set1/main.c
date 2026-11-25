#include <assert.h>
#include <stdarg.h>

// a function with a variable number of arguments, whose writes DFCC checks
// against the write set that its caller passes
void set_all(int n, ...)
{
  va_list ap;
  va_start(ap, n);
  for(int i = 0; i < n; i++)
  {
    int *p = va_arg(ap, int *);
    *p = 1;
  }
  va_end(ap);
}

void foo(int *x, int *y) __CPROVER_assigns(*x, *y)
{
  set_all(2, x, y);
}

int main()
{
  int a, b;
  foo(&a, &b);
  assert(a == 1 && b == 1);
  return 0;
}
