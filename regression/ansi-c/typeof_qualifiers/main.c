// C23 6.7.3.6p4 and p5: typeof yields the type of its operand and preserves
// all qualifiers, as GCC's __typeof__ does. The values of expressions that are
// not lvalues have unqualified types.

#define SAME(a, b) __builtin_types_compatible_p(a, b)

const int ci = 1;
volatile int vi;
const volatile int cvi;
const int carr[2] = {1, 2};
const int cf(void);
int x;
const struct
{
  int m;
} cs = {1};

_Static_assert(SAME(typeof(ci) *, const int *), "const");
_Static_assert(SAME(__typeof__(vi) *, volatile int *), "volatile");
_Static_assert(SAME(typeof(cvi) *, const volatile int *), "const volatile");
_Static_assert(SAME(typeof(const int) *, const int *), "type name");
_Static_assert(SAME(typeof(carr[0]) *, const int *), "array element");
_Static_assert(SAME(typeof(*&ci) *, const int *), "dereference");
_Static_assert(SAME(typeof(cs.m) *, const int *), "member of a const struct");
_Static_assert(SAME(const typeof(x) *, const int *), "specifier qualifier");

_Static_assert(SAME(typeof(ci + 0) *, int *), "arithmetic");
_Static_assert(SAME(typeof((const int)x) *, int *), "cast");
_Static_assert(SAME(typeof(cf()) *, int *), "function call");
_Static_assert(SAME(typeof(x ? ci : ci) *, int *), "conditional");
_Static_assert(SAME(typeof((x, ci)) *, int *), "comma");

int main(void)
{
  // __auto_type infers the type after lvalue conversion, without qualifiers
  __auto_type a = ci;
  a = 2;
  typeof(cf()) b = 0;
  b = 1;
  return a + b - 3;
}
