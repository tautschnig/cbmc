int main(void)
{
  unsigned int x = 0;

  // The accelerator of this loop needs no quantifier.
  while(x < 0x0fffffff)
    x += 2;

  // x is 0x10000000 after the loop, which --unwind 3 reaches only through
  // the accelerator
  __CPROVER_assert(x != 0x10000000, "reachable after 2^27 iterations");

  int a[8];
  int i = 0;

  // The loop condition is not monotone, so the accelerator of this loop
  // assumes a quantified formula.
  while(i < 8 && a[i] != 0)
    ++i;

  __CPROVER_assert(i <= 8, "i is at most 8");
  return 0;
}
