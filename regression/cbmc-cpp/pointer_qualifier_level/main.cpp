// N5008 [dcl.ptr]/1: in `T * cv1 * cv2 D', cv1 qualifies the pointer formed
// by the first `*' (the inner one) and cv2 the outer pointer.
#include <cassert>

char a = 'a', b = 'b';
char *pa = &a, *pb = &b;

// a volatile pointer to char *, as in the declarator of glibc's
// strtod(const char *, char **__restrict)
char **volatile d;

int f(char *const *)
{
  return 1;
}

int f(char **)
{
  return 2;
}

int first_char(char **__restrict end)
{
  return **end;
}

int main()
{
  char **x = &pa;
  d = x;
  assert(*d == pa);

  char *const *p = &pa; // p: pointer to const pointer to char
  p = &pb;              // p itself is not const
  assert(**p == 'b');

  char **const q = &pa; // q: const pointer to pointer to char
  *q = pb;              // *q is not const
  assert(pa == &b);
  pa = &a;

  const char *const names[] = {"a", "bc"};
  const char *const *argv = names;
  ++argv;
  assert(argv[0][1] == 'c');

  // overload resolution sees the qualifier at the right level
  assert(f(p) == 1);
  assert(f(x) == 2);

  assert(first_char(x) == 'a');

  return 0;
}
