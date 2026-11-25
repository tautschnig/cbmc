// C23 6.7.3.6p5: typeof_unqual yields the non-atomic unqualified version of
// the type of its operand. An array and its element type are identically
// qualified (C23 6.2.5p31). GCC 14 and Clang 19 also accept
// __typeof_unqual__ and __typeof_unqual.

#define SAME(a, b) __builtin_types_compatible_p(a, b)

const volatile int cv;
_Atomic int ai;
int *restrict rp;
const int ca[3];
const volatile int cm[2][3];
struct S
{
  const int m;
} s;
typedef const int CI;

_Static_assert(SAME(typeof_unqual(cv) *, int *), "const volatile");
_Static_assert(SAME(typeof_unqual(ai) *, int *), "_Atomic");
_Static_assert(SAME(typeof_unqual(rp) *, int **), "restrict");
_Static_assert(SAME(typeof_unqual(ca) *, int (*)[3]), "array");
_Static_assert(SAME(typeof_unqual(cm) *, int (*)[2][3]), "array of arrays");
_Static_assert(SAME(typeof_unqual(s.m) *, int *), "member");
_Static_assert(SAME(typeof_unqual(CI) *, int *), "typedef");
_Static_assert(SAME(typeof_unqual(const int) *, int *), "type name");
_Static_assert(
  SAME(typeof_unqual(const char *) *, const char **),
  "the pointed-to type keeps its qualifiers");
_Static_assert(SAME(__typeof_unqual__(cv) *, int *), "__typeof_unqual__");
_Static_assert(SAME(__typeof_unqual(cv) *, int *), "__typeof_unqual");
_Static_assert(SAME(const typeof_unqual(cv) *, const int *), "outer const");
_Static_assert(SAME(typeof(ca) *, const int (*)[3]), "typeof keeps them");

int main(void)
{
  typeof_unqual(ca) a;
  a[0] = 1;
  typeof_unqual(cm) b;
  b[1][2] = 2;
  return a[0] + b[1][2] - 3;
}
