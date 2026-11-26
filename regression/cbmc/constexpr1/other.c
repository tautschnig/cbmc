// a different object than N in main.c (internal linkage, C23 6.2.2p3)
constexpr int N = 42;

int other(void)
{
  return N;
}
