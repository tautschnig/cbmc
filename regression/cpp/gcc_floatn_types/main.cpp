// GCC 13 and later support _Float32, _Float64, _Float128, _Float32x and
// _Float64x in C++ (P1467R9), and glibc's headers use these types in C++
// (e.g., strtof32 in stdlib.h) instead of declaring typedefs for them.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13
_Float32 f32 = 1.0f32;
_Float64 f64 = 1.0f64;
_Float128 f128 = 1.0f128;
_Float32x f32x;
_Float64x f64x;

extern "C" _Float32 my_strtof32(const char *, char **) noexcept(true);

static_assert(sizeof(_Float32) == 4, "_Float32 is binary32");
static_assert(sizeof(_Float64) == 8, "_Float64 is binary64");
static_assert(sizeof(_Float128) == 16, "_Float128 is binary128");
#endif

int main()
{
  return 0;
}
