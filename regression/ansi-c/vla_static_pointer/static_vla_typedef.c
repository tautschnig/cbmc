int f(int m)
{
  typedef int row[m];
  // C11 6.7.6.2p2: variable length array with static storage duration, via a
  // typedef name; a pointer to it is fine
  static row *q, E;
  return q == &E;
}

int main(void)
{
  return f(1);
}
