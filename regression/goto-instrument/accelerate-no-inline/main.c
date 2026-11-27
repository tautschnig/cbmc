void opaque(unsigned int);

unsigned int add_two(unsigned int z)
{
  return z + 2;
}

int main(void)
{
  unsigned int x = 0;

  while(x < 0x0fffffff)
  {
    // opaque has no body: --accelerate replaces the call by an evaluation of
    // its argument
    opaque(x);
    x = add_two(x);
  }

  // x is 0x10000000 after the loop, which --unwind 3 reaches only through
  // the accelerator
  __CPROVER_assert(x != 0x10000000, "reachable after 2^27 iterations");
  return 0;
}
