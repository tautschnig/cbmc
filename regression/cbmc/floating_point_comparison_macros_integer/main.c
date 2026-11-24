// GCC and Clang accept one integer argument to the C17 7.12.14 comparison
// macros and convert it to the floating type of the other argument, as the
// usual arithmetic conversions do: isless(d, 0) is d < 0.0 (iputils' ping).
// glibc's <math.h> defines isless(x, y) as __builtin_isless(x, y).
#include <assert.h>

enum e
{
  ZERO,
  ONE
};

struct s
{
  int bit_field : 3;
};

int main(void)
{
  double d = 0.5, n = __builtin_nan("");
  float f = 16777216.0f; // 2^24
  long double l = -1;
  int i = -1;
  enum e one = ONE;
  _Bool t = 1;
  char c = 'a';
  struct s s = {-2};
  unsigned long long u = 18446744073709551615ULL;

  assert(__builtin_isless(d, 1) && !__builtin_isless(d, 0));
  assert(__builtin_isgreater(1, d) && __builtin_isgreaterequal(i, l));
  assert(__builtin_islessequal(l, i) && !__builtin_islessgreater(i, l));
  // 16777217 is converted to float, which rounds it to 16777216
  assert(
    !__builtin_isless(f, 16777217) && !__builtin_islessgreater(16777217, f));
  assert(__builtin_isless(d, one) && __builtin_isgreater(d, ZERO));
  assert(__builtin_isless(d, t) && __builtin_isless(d, i < 0));
  assert(__builtin_isless(d, c) && __builtin_isgreater(d, s.bit_field));
  assert(__builtin_isless(f, u) && __builtin_isless(l, u));
  assert(__builtin_isunordered(n, 1) && !__builtin_isunordered(d, 1));
  assert(!__builtin_isless(n, 1) && !__builtin_isgreaterequal(1, n));
  __CPROVER_assert(0, "WRONG (must FAIL)");
  return 0;
}
