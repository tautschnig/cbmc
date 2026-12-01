int main(void)
{
  __CPROVER_integer x = -1;
  double d = x;
  __CPROVER_assert(d == -1.0, "negative mathematical integer to double");
  return 0;
}
