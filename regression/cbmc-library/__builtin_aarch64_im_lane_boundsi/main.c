// GCC's arm_neon.h checks lane numbers with this built-in; it is declared
// explicitly so that the test also runs on other architectures.
void __builtin_aarch64_im_lane_boundsi(
  __CPROVER_size_t vector_size,
  __CPROVER_size_t element_size,
  int lane);

int main()
{
  int lane;
  __CPROVER_assume(lane >= 0 && lane < 4);
  // a vector of four 4-byte elements
  __builtin_aarch64_im_lane_boundsi(16, 4, lane);
  // out of range
  __builtin_aarch64_im_lane_boundsi(16, 4, 4);
  return 0;
}
