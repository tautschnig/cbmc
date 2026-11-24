// GCC: "unsupported non-standard suffix on floating constant"
#if defined(__GNUC__) && !defined(__clang__)
double d = 1.0f128x;
#else
#  error "_Float128x requires GCC"
#endif

int main(void)
{
  return 0;
}
