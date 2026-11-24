// Enumerations whose values do not fit 64 bits: GCC uses __int128 or
// unsigned __int128 for the enumeration constants and the enumerated type
// (C23 6.7.2.2 permits extended integer types), while Clang warns and wraps
// around to 64 bits.
#define CONCAT(a, b) a##b
#define CONCAT2(a, b) CONCAT(a, b)
#define STATIC_ASSERT(condition)                                               \
  int CONCAT2(some_array, __LINE__)[(condition) ? 1 : -1]

#ifdef __SIZEOF_INT128__
enum big
{
  A = 0xffffffffffffffffUL,
  B, // 2^64
  B_SIZE_IN_LIST = sizeof(B)
};

enum big2
{
  C = -1,
  D = 0xffffffffffffffffUL
};

enum big3
{
  E = (__int128)1 << 100,
  F
};

enum big4
{
  G = 0x7fffffffffffffffL,
  H, // 2^63, which only fits a signed type wider than long
  H_SIZE_IN_LIST = sizeof(H)
};

#  ifdef __clang__
STATIC_ASSERT(sizeof(enum big) == 8);
STATIC_ASSERT(B == 0);
STATIC_ASSERT(B_SIZE_IN_LIST == 8);
STATIC_ASSERT(sizeof(enum big2) == 8);
STATIC_ASSERT(D == -1);
STATIC_ASSERT(sizeof(enum big3) == 8);
STATIC_ASSERT(E == 0 && F == 1);
STATIC_ASSERT(H < 0);
STATIC_ASSERT(H_SIZE_IN_LIST == 8);
#  else
STATIC_ASSERT(sizeof(enum big) == 16);
STATIC_ASSERT(sizeof(A) == 16);
STATIC_ASSERT(B == (unsigned __int128)1 << 64);
STATIC_ASSERT(B_SIZE_IN_LIST == 16);
STATIC_ASSERT(sizeof(enum big2) == 16);
STATIC_ASSERT(D > 0 && C < 0);
STATIC_ASSERT(sizeof(enum big3) == 16);
STATIC_ASSERT(F - E == 1);
STATIC_ASSERT((enum big3)(-1) > 0);
STATIC_ASSERT(H > 0);
STATIC_ASSERT(H_SIZE_IN_LIST == 16);
#  endif
STATIC_ASSERT(sizeof(enum big4) == 8);
#endif

int main(void)
{
  return 0;
}
