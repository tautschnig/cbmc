#ifndef __GNUC__
unsigned __builtin_addc(unsigned, unsigned, unsigned, unsigned *);
#endif

int main(void)
{
  unsigned *carry_out = 0;
  __builtin_addc(1u, 2u, 0u, carry_out);
  return 0;
}
