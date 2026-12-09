#include <assert.h>
#include <limits.h>

#ifndef __GNUC__
// clang-format off
unsigned __builtin_addc(unsigned, unsigned, unsigned, unsigned *);
unsigned long __builtin_addcl(unsigned long, unsigned long, unsigned long, unsigned long *);
unsigned long long __builtin_addcll(unsigned long long, unsigned long long, unsigned long long, unsigned long long *);
unsigned __builtin_subc(unsigned, unsigned, unsigned, unsigned *);
unsigned long __builtin_subcl(unsigned long, unsigned long, unsigned long, unsigned long *);
unsigned long long __builtin_subcll(unsigned long long, unsigned long long, unsigned long long, unsigned long long *);
unsigned char __builtin_addcb(unsigned char, unsigned char, unsigned char, unsigned char *);
unsigned short __builtin_addcs(unsigned short, unsigned short, unsigned short, unsigned short *);
unsigned char __builtin_subcb(unsigned char, unsigned char, unsigned char, unsigned char *);
unsigned short __builtin_subcs(unsigned short, unsigned short, unsigned short, unsigned short *);
// clang-format on
#endif

unsigned nondet_unsigned(void);
unsigned long long nondet_unsigned_long_long(void);

void check_concrete(void)
{
  // the values that GCC 15 and 16 and Clang 21 compute
  unsigned c;
  assert(__builtin_addc(UINT_MAX, 1u, 1u, &c) == 1u && c == 1u);
  assert(__builtin_addc(1u, 2u, 5u, &c) == 8u && c == 0u);
  // both additions overflow
  assert(
    __builtin_addc(UINT_MAX, UINT_MAX, UINT_MAX, &c) == UINT_MAX - 2u &&
    c == 1u);
  assert(__builtin_subc(5u, 2u, 1u, &c) == 2u && c == 0u);
  assert(__builtin_subc(1u, 0u, 2u, &c) == UINT_MAX && c == 1u);
  // both subtractions overflow
  assert(__builtin_subc(0u, UINT_MAX, UINT_MAX, &c) == 2u && c == 1u);

  // carry_in is unsigned long, not unsigned int as in the GCC manual
  unsigned long cl;
  assert(__builtin_addcl(0ul, 0ul, ULONG_MAX, &cl) == ULONG_MAX && cl == 0ul);
  assert(__builtin_subcl(0ul, 0ul, ULONG_MAX, &cl) == 1ul && cl == 1ul);
  assert(__builtin_addcl(ULONG_MAX, 0ul, 1ul, &cl) == 0ul && cl == 1ul);

  unsigned long long cll;
  assert(__builtin_addcll(ULLONG_MAX, 1ull, 0ull, &cll) == 0ull && cll == 1ull);
  assert(__builtin_subcll(0ull, 1ull, 0ull, &cll) == ULLONG_MAX && cll == 1ull);

  // Clang's unsigned char and unsigned short variants
  unsigned char cb;
  assert(__builtin_addcb(200, 100, 1, &cb) == 45 && cb == 1);
  assert(__builtin_subcb(100, 200, 0, &cb) == 156 && cb == 1);
  unsigned short cs;
  assert(__builtin_addcs(USHRT_MAX, 0, 1, &cs) == 0 && cs == 1);
  assert(__builtin_subcs(1, 0, 1, &cs) == 0 && cs == 0);

  // the arguments are converted as if by assignment
  assert(__builtin_addc(-1, 1.5, 0, &c) == 0u && c == 1u);
}

void check_symbolic(void)
{
  unsigned a = nondet_unsigned();
  unsigned b = nondet_unsigned();
  unsigned carry_in = nondet_unsigned();
  unsigned c;

  unsigned long long sum = (unsigned long long)a + b + carry_in;
  assert(__builtin_addc(a, b, carry_in, &c) == (unsigned)sum);
  assert(c == (sum > UINT_MAX));

  assert(__builtin_subc(a, b, carry_in, &c) == a - b - carry_in);
  assert(c == ((unsigned long long)a < (unsigned long long)b + carry_in));

  unsigned long long x = nondet_unsigned_long_long();
  unsigned long long y = nondet_unsigned_long_long();
  unsigned long long cll;
  assert(__builtin_addcll(x, y, 1ull, &cll) == x + y + 1ull);
  assert(cll == (y >= ULLONG_MAX - x));
  assert(__builtin_subcll(x, y, 1ull, &cll) == x - y - 1ull);
  assert(cll == (x <= y));
}

int main(void)
{
  check_concrete();
  check_symbolic();
  return 0;
}
