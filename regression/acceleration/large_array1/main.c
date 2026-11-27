#define SIZE (1u << 20)

unsigned nondet_unsigned(void);

int main(void)
{
  // A loop over an array of 2^20 + 1 bytes. The SAT queries of the
  // accelerator encoded such arrays bit by bit, which took more than 10 GB
  // of memory for this program. Large arrays now use the array theory.
  char buf[SIZE + 1];
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= SIZE);
  for(unsigned i = 0; i < n; ++i)
    buf[i] = 'x';
  buf[n] = 0;

  unsigned len = 0;
  while(buf[len] != 0)
    ++len;

  // The test is about the accelerate step: its memory and its SAT queries
  // finishing within their time limit, which gives two accelerators.
  return len;
}
