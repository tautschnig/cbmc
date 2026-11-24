// The value of N, 2^128, is not representable in any integer type: GCC
// reports an error, Clang warns and wraps around.
#ifdef __SIZEOF_INT128__
enum e
{
  M = (unsigned __int128)-1,
  N
};
#else
enum e
{
  M = 0xffffffffffffffffULL,
  N
};
#endif

int main(void)
{
  return 0;
}
