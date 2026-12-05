// header1.h and header2.h are only included via -Xclang (see test.desc)
#if !defined(FROM_HEADER1) || !defined(FROM_HEADER2)
#  error "-Xclang -include was not passed to Clang"
#endif

int main(void)
{
  return FROM_HEADER1 + FROM_HEADER2 - 3;
}
