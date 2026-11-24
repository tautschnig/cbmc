int f(int m)
{
  int vla[m];
  // C11 6.7.6.2p2: variable length array with static storage duration, via
  // typeof; a pointer to it is fine
  static __typeof__(vla) *q, E;
  q = &vla;
  return q == &E;
}

int main(void)
{
  return f(1);
}
