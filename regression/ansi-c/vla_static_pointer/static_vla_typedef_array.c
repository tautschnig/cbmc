int f(int m)
{
  typedef int row[m];
  // C11 6.7.6.2p4: an array of variable length arrays is a variable length
  // array, which may not have static storage duration (C11 6.7.6.2p2)
  static row E[2];
  return E[0][0];
}

int main(void)
{
  return f(1);
}
