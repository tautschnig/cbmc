// GCC 15 and later, and Clang 21, define va_start(...) as
// __builtin_c23_va_start(__VA_ARGS__) in C23 mode (GCC's default since
// version 15). The second argument is optional, and va_start always starts
// after the last named parameter. The va_list types of several targets are
// selected with --arch and --os.
int one_argument(int n, ...)
{
  __builtin_va_list ap;
  __builtin_c23_va_start(ap);
  int s = 0;
  for(int i = 0; i < n; ++i)
    s += __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return s;
}

double two_arguments(int n, ...)
{
  __builtin_va_list ap;
  __builtin_c23_va_start(ap, n);
  int i = __builtin_va_arg(ap, int);
  double d = __builtin_va_arg(ap, double);
  __builtin_va_end(ap);
  return i + d;
}

int not_last(char c, int m, ...)
{
  int k = 0;
  __builtin_va_list ap;
  // starts after m; the further arguments are not evaluated
  __builtin_c23_va_start(ap, c, k++);
  int r = __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return r + k;
}

void store(int n, ...)
{
  __builtin_va_list ap;
  __builtin_c23_va_start(ap);
  int *p = __builtin_va_arg(ap, int *);
  *p = n;
  __builtin_va_end(ap);
}

int restart(int n, ...)
{
  __builtin_va_list ap;
  __builtin_c23_va_start(ap);
  int first = __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  __builtin_c23_va_start(ap, n);
  int again = __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return first == again;
}

int main(void)
{
  __CPROVER_assert(one_argument(3, 1, 2, 3) == 6, "one argument");
  __CPROVER_assert(two_arguments(1, 2, 0.5) == 2.5, "two arguments");
  __CPROVER_assert(not_last(1, 2, 44) == 44, "second argument ignored");
  int x = 0;
  store(1, &x);
  __CPROVER_assert(x == 1, "store through a pointer argument");
  __CPROVER_assert(restart(1, 42), "va_start after va_end");
  return 0;
}
