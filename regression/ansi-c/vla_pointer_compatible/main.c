int main(int argc, char *argv[])
{
  (void)argv;
  int n = argc + 1;

  // Each of these declarations has its own array size symbol for [n], but
  // array types are compatible if one of the sizes is not a constant
  // (C11 6.7.6.2p6).
  int m[5][n];
  int(*q)[5][n] = &m;
  int(*r)[n] = m;
  int(*s)[n] = &m[1];
  int(**pp)[n] = &r;
  int(*a[2])[n] = {r, s};
  int(*(*pa)[2])[n] = &a;
  r = argc ? r : s;

  // pointer subtraction requires compatible types (C11 6.5.6p3)
  long d = s - r;
  long e = &m[2] - r;

  // a variable and a constant size
  int x[3][4];
  int(*px)[3][n] = &x;

  return (q == &m) + (*pp == r) + ((*pa)[1] == s) + (px == &x) + (int)(d + e);
}
