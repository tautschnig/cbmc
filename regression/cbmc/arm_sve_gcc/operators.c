#if defined(__aarch64__) && defined(__GNUC__) && !defined(__clang__) &&        \
  __GNUC__ >= 10
#  include <arm_sve.h>
#else
typedef struct
{
  unsigned char data[256];
} svint32_t;
#endif

// GCC supports some operators on SVE vectors
// (__ARM_FEATURE_SVE_VECTOR_OPERATORS), CBMC does not.
svint32_t add(svint32_t a, svint32_t b)
{
  return a + b;
}

int main(void)
{
  return 0;
}
