// GCC does not support _Float128x on any target: "'_Float128x' is not
// supported on this target". We used to give it the format of _Float128.
#if defined(__GNUC__) && !defined(__clang__)
_Float128x x;
#else
#  error "_Float128x requires GCC"
#endif

int main(void)
{
  return 0;
}
