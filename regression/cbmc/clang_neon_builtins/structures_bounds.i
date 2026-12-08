// Loads and stores of multiple structures beyond the end of an array, as
// Clang 21's <arm_neon.h> makes them for vst3_u8 and vld4q_f32
// (little-endian).
typedef float float32_t;
typedef signed char int8_t;
typedef unsigned char uint8_t;

typedef __attribute__((neon_vector_type(8))) int8_t int8x8_t;
typedef __attribute__((neon_vector_type(16))) uint8_t uint8x16_t;
typedef struct uint8x16x4_t
{
  uint8x16_t val[4];
} uint8x16x4_t;

int main(void)
{
  // vst3_u8 writes 24 bytes
  int8x8_t v = {1, 2, 3, 4, 5, 6, 7, 8};
  uint8_t small_store[23];
  __builtin_neon_vst3_v(small_store, v, v, v, 16);

  // vld4q_f32 reads 16 floats
  float32_t small_load[15];
  uint8x16x4_t result;
  __builtin_neon_vld4q_v(&result, small_load, 41);

  return 0;
}
