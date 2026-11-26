// The encodings of decimal floating-point constants, as GCC 16 produces them
// on AArch64 (and x86-64): binary integer decimal (BID), keeping the exponent
// of the literal, rounding to nearest, ties to even, clamping the exponent,
// and with infinity on overflow.
#include <stdint.h>
#include <string.h>

// Clang does not support decimal floating-point types.
#if defined(__GNUC__) && !defined(__clang__)

#  define C32(x, e)                                                            \
    do                                                                         \
    {                                                                          \
      _Decimal32 v = x;                                                        \
      uint32_t u;                                                              \
      memcpy(&u, &v, 4);                                                       \
      __CPROVER_assert(u == e, #x);                                            \
    } while(0)
#  define C64(x, e)                                                            \
    do                                                                         \
    {                                                                          \
      _Decimal64 v = x;                                                        \
      uint64_t u;                                                              \
      memcpy(&u, &v, 8);                                                       \
      __CPROVER_assert(u == e, #x);                                            \
    } while(0)
#  define C128(x, h, l)                                                        \
    do                                                                         \
    {                                                                          \
      _Decimal128 v = x;                                                       \
      uint64_t u[2];                                                           \
      memcpy(u, &v, 16);                                                       \
      __CPROVER_assert(u[1] == h && u[0] == l, #x);                            \
    } while(0)

static _Decimal64 zero_initialized;
_Decimal64 partly_initialized[2] = {0};
enum
{
  FIVE = 5
};

int main(void)
{
  // literals
  C64(0.dd, 0x31c0000000000000ULL);
  C64(0.0dd, 0x31a0000000000000ULL);
  C64(0E400dd, 0x5fe0000000000000ULL);
  C64(0E-500dd, 0x0000000000000000ULL);
  C64(1.dd, 0x31c0000000000001ULL);
  C64(1.0dd, 0x31a000000000000aULL);
  C64(1.50dd, 0x3180000000000096ULL);
  C64(0.1dd, 0x31a0000000000001ULL);
  C64(1E-398dd, 0x0000000000000001ULL);
  C64(9.999999999999999E384dd, 0x77fb86f26fc0ffffULL);
  C64(9999999999999999.dd, 0x6c7386f26fc0ffffULL);
  C64(9007199254740991.dd, 0x31dfffffffffffffULL);
  C64(9007199254740992.dd, 0x6c70000000000000ULL);
  C64(1E384dd, 0x5fe38d7ea4c68000ULL);
  C64(1E369dd, 0x5fe0000000000001ULL);
  C64(12345678901234567.dd, 0x31e462d53c8abac1ULL);
  C64(12345678901234565.dd, 0x31e462d53c8abac0ULL);
  C64(12345678901234575.dd, 0x31e462d53c8abac2ULL);
  C64(99999999999999995.dd, 0x32038d7ea4c68000ULL);
  C64(1E-399dd, 0x0000000000000000ULL);
  C64(5E-399dd, 0x0000000000000000ULL);
  C64(6E-399dd, 0x0000000000000001ULL);
  C64(15E-399dd, 0x0000000000000002ULL);
  C64(25E-399dd, 0x0000000000000002ULL);
  C64(1.0E-398dd, 0x0000000000000001ULL);
  C64(123E-400dd, 0x0000000000000001ULL);
  C32(0.df, 0x32800000U);
  C32(1.df, 0x32800001U);
  C32(0.1df, 0x32000001U);
  C32(9.999999E96df, 0x77f8967fU);
  C32(1E-101df, 0x00000001U);
  C32(1E96df, 0x5f8f4240U);
  C32(8388607.df, 0x32ffffffU);
  C32(8388608.df, 0x6ca00000U);
  C32(1234567.5df, 0x3292d688U);
  C32(12345675.df, 0x3312d688U);
  C128(0.dl, 0x3040000000000000ULL, 0x0000000000000000ULL);
  C128(1.dl, 0x3040000000000000ULL, 0x0000000000000001ULL);
  C128(0.1dl, 0x303e000000000000ULL, 0x0000000000000001ULL);
  C128(
    9.999999999999999999999999999999999E6144dl,
    0x5fffed09bead87c0ULL,
    0x378d8e63ffffffffULL);
  C128(1E-6176dl, 0x0000000000000000ULL, 0x0000000000000001ULL);
  C128(1E6144dl, 0x5ffe314dc6448d93ULL, 0x38c15b0a00000000ULL);
  C128(
    12345678901234567890123456789012345.dl,
    0x30423cde6fff9732ULL,
    0xde825cd07e96aff2ULL);
  C64(1.5DD, 0x31a000000000000fULL);
  C32(2.5DF, 0x32000019U);
  C128(3.5DL, 0x303e000000000000ULL, 0x0000000000000023ULL);
  C64(1E385dd, 0x7800000000000000ULL); // overflow

  // negation flips the sign bit
  C64(-0.dd, 0xb1c0000000000000ULL);
  C64(-1E-398dd, 0x8000000000000001ULL);
  C128(-1.dl, 0xb040000000000000ULL, 0x1ULL);
  _Decimal64 one = 1.dd, minus_one = -one, plus = +minus_one;
  C64(minus_one, 0xb1c0000000000001ULL);
  C64(plus, 0xb1c0000000000001ULL);
  C64(-minus_one, 0x31c0000000000001ULL);
  __CPROVER_assert(__builtin_signbit(minus_one), "signbit");
  __CPROVER_assert(!__builtin_signbit(one), "!signbit");

  // conversions of integer constants have exponent 0
  C64(1, 0x31c0000000000001ULL);
  C64(-3, 0xb1c0000000000003ULL);
  C64('a', 0x31c0000000000061ULL);
  C64(FIVE, 0x31c0000000000005ULL);
  C64(12345678901234567LL, 0x31e462d53c8abac1ULL);
  C32(16777217, 0x3319999aU);
  C128(-1, 0xb040000000000000ULL, 0x1ULL);
  C64((_Decimal64)2, 0x31c0000000000002ULL);

  // zero-initialization gives all-zero bits, while 0 has exponent 0
  C64(zero_initialized, 0);
  C64(partly_initialized[0], 0x31c0000000000000ULL);
  C64(partly_initialized[1], 0);

  return 0;
}

#else

int main(void)
{
  return 0;
}

#endif
