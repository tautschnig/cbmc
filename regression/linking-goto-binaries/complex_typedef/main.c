typedef double number;
number get_real(void);
int main(void)
{
  number x = get_real();
  __CPROVER_assert(x == 1.0, "real part");
  return 0;
}
