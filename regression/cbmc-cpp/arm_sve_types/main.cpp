// glibc's math.h declares SVE vector math functions on AArch64 with the SVE
// types that GCC (10 and later) and Clang (11 and later) provide, also when
// it is included in C++ code.
#if defined(__aarch64__) && defined(__GNUC__) &&                               \
  (__GNUC__ >= 10 || defined(__clang__))
__SVFloat32_t f32(__SVFloat32_t x, __SVBool_t pg);
__SVFloat64_t f64(__SVFloat64_t x, __SVBool_t pg);
#endif

int main()
{
  return 0;
}
