// The shifts are in functions with C++ linkage: main and extern "C"
// functions are checked according to the C standard selected by --c*.

// Shifting a 1 into the sign bit: defined in C++98 and, after CWG 1457, in
// C++11 to C++17.
int into_sign_bit(int value, int distance)
{
  return value << distance;
}

// Shifting a 1 beyond the sign bit is undefined.
int beyond_sign_bit(int value, int distance)
{
  return value << distance;
}

int main()
{
  into_sign_bit(1, 31);
  beyond_sign_bit(3, 31);
}
