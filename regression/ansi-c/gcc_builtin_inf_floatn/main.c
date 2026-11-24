// GCC's built-in functions that return infinity of a _FloatN or _FloatNx
// type are constant expressions. glibc's math.h uses them for HUGE_VAL_F32,
// HUGE_VAL_F64X etc.
#define CONCAT(a, b) a##b
#define CONCAT2(a, b) CONCAT(a, b)
#define STATIC_ASSERT(condition)                                               \
  int CONCAT2(some_array, __LINE__)[(condition) ? 1 : -1]

#if defined(__GNUC__) && !defined(__clang__)
_Float32 f32 = __builtin_inff32();
_Float64 f64 = __builtin_huge_valf64();
_Float128 f128 = __builtin_inff128();
_Float32x f32x = __builtin_huge_valf32x();
_Float64x f64x = __builtin_inff64x();

STATIC_ASSERT(sizeof(__builtin_huge_valf32()) == 4);
STATIC_ASSERT(sizeof(__builtin_inff64()) == 8);
STATIC_ASSERT(sizeof(__builtin_huge_valf128()) == 16);
STATIC_ASSERT(sizeof(__builtin_inff32x()) == 8);
STATIC_ASSERT(sizeof(__builtin_huge_valf64x()) == sizeof(_Float64x));
#endif

int main(void)
{
  return 0;
}
