#include <assert.h>
#include <stdint.h>

// GCC declares the SVE types and intrinsics at `#pragma GCC aarch64
// "arm_sve.h"` in its arm_sve.h (GCC 10 and later). CBMC models the types as
// opaque structs and declares the intrinsics without a body: any use of their
// results must be reported.
#if defined(__aarch64__) && defined(__GNUC__) && !defined(__clang__) &&        \
  __GNUC__ >= 10
#  include <arm_sve.h>
#else
// Elsewhere, the test declares the types and intrinsics it uses, without a
// body, so that the expected output is the same.
typedef struct
{
  unsigned char data[32];
} svbool_t;
typedef struct
{
  unsigned char data[256];
} svuint8_t;
typedef struct
{
  unsigned char data[256];
} svuint64_t;
svbool_t svptrue_b64(void);
svuint64_t svdup_u64(uint64_t);
uint64_t svcntb(void);
svuint64_t svld1_u64(svbool_t, const uint64_t *);
svuint64_t svcnt_u64_x(svbool_t, svuint64_t);
svuint64_t svadd_u64_x(svbool_t, svuint64_t, svuint64_t);
uint64_t svaddv_u64(svbool_t, svuint64_t);
svbool_t svwhilelt_b8_s32(int32_t, int32_t);
svuint8_t svld1_u8(svbool_t, const uint8_t *);
svuint8_t svcnt_u8_x(svbool_t, svuint8_t);
uint64_t svaddv_u8(svbool_t, svuint8_t);
#endif

// PostgreSQL 18's pg_popcount_sve (src/port/pg_popcount_aarch64.c), which it
// calls only if the processor supports SVE
__attribute__((target("arch=armv8-a+sve"))) static uint64_t
popcount_sve(const char *buf, int bytes)
{
  svbool_t pred = svptrue_b64();
  svuint64_t accum = svdup_u64(0);
  uint32_t vec_len = svcntb();
  uint64_t popcnt = 0;

  if(bytes >= vec_len)
  {
    svuint64_t vec = svld1_u64(pred, (const uint64_t *)buf);
    accum = svadd_u64_x(pred, accum, svcnt_u64_x(pred, vec));
    buf += vec_len;
    bytes -= vec_len;
  }
  popcnt += svaddv_u64(pred, accum);

  if(bytes > 0)
  {
    pred = svwhilelt_b8_s32(0, bytes);
    svuint8_t vec = svld1_u8(pred, (const uint8_t *)buf);
    popcnt += svaddv_u8(pred, svcnt_u8_x(pred, vec));
  }

  return popcnt;
}

int main(void)
{
  char buf[32] = {1};
  uint64_t n = popcount_sve(buf, sizeof(buf));
  assert(n == 1);
  return 0;
}
