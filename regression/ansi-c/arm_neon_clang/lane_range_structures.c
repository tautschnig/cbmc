#include <arm_neon.h>

void store(int16_t *p, int16x8x3_t v)
{
  // Clang: error: argument value 8 is outside the valid range [0, 7]
  vst3q_lane_s16(p, v, 8);
}

int main(void)
{
  return 0;
}
