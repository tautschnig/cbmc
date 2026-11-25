// Left shifts of signed values, as specified by [expr.shift]:
// - C++98 and C++03: shifting a 1 into the sign bit is not undefined
// - C++11 to C++17 (with CWG 1457, a defect report against C++11): E1 * 2^E2
//   must be representable in the corresponding unsigned type, which allows
//   shifting into, but not past, the sign bit; negative values are undefined
// - C++20 (not supported by CBMC yet): E1 * 2^E2 modulo 2^N, for any E1
int shifts(int one, int minus, int two)
{
  int a = one << 31;
  int b = minus << 1;
  int c = two << 31;
  return a ^ b ^ c;
}

int main()
{
  // in a function other than main, which is not checked as C++ code
  return shifts(1, -1, 2);
}
