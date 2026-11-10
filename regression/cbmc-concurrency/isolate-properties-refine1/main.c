int x;

void writer()
{
  x = 1;
  x = 2;
}

int main()
{
__CPROVER_ASYNC_1:
  writer();
  int r1 = x;
  int r2 = x;
  __CPROVER_assert(r1 != 1, "sees the first write");
  // Coherence: once the second write is seen, the first one is not.
  __CPROVER_assert(!(r1 == 2 && r2 == 1), "coherent");
}
