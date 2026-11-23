int main(void)
{
  unsigned s = 0;
  unsigned t = 0;
  unsigned i = 0;
  unsigned j = 0;

  while(i < 0x0ffffff0)
  {
    j = 0;
    while(j < 7)
    {
      s++;
      j++;
    }
    t += 3;
    i++;
  }

  __CPROVER_assert(i == 0x0ffffff0, "outer counter");
  __CPROVER_assert(j == 7, "inner counter");
  __CPROVER_assert(s == 7 * 0x0ffffff0, "inner sum");
  __CPROVER_assert(t == 3 * 0x0ffffff0, "outer sum");
  __CPROVER_assert(s != 7 * 0x0ffffff0, "reachable");
  return 0;
}
