// With -O2 -D_FORTIFY_SOURCE=2, glibc 2.40 and later declare overloadable
// functions with pass_object_size parameters, for example open, for Clang.
#include <fcntl.h>

struct S
{
  int a;
};

__attribute__((overloadable)) int f(int a)
{
  return a;
}
__attribute__((overloadable)) int f(int a, int b)
{
  return a + b;
}
__attribute__((overloadable)) int
f(struct S *a, struct S *b, const struct S *c, const struct S *d)
{
  return 0;
}
static __attribute__((overloadable)) int f(double d, int n)
{
  return n;
}
__attribute__((overloadable)) int
f(const char *const __attribute__((pass_object_size(1))) p, int n)
{
  return n;
}

__attribute__((overloadable)) int g(int a)
{
  return 1;
}
__attribute__((overloadable)) int g(long a)
{
  return 2;
}

static __attribute__((overloadable)) int h(int a, ...)
  __attribute__((unavailable("h takes one argument")));
__attribute__((overloadable)) int h(int a) __attribute__((enable_if(1, "")))
{
  return a;
}

__attribute__((overloadable)) int k(int a, ...);
__attribute__((overloadable)) int k(int a);

int open_log(const char *path)
{
  return open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
}

int main(void)
{
  struct S s;
  char buffer[4];
  int result = f(1) + f(1, 2) + f(&s, &s, &s, &s) + f(1.0, 2) + f(buffer, 3) +
               g(1) + g(1L) + h(1);
#ifdef UNRANKED
  // Clang chooses g(int), as the promotion of char to int is better than the
  // conversion to long, but goto-cc does not rank these conversions
  char c = 'a';
  result += g(c);
#endif
#ifdef UNAVAILABLE
  // Clang: "'h' is unavailable: h takes one argument"
  result += h(1, 2);
#endif
#ifdef AMBIGUOUS
  // Clang: "call to 'k' is ambiguous"
  result += k(1);
#endif
  return result;
}
