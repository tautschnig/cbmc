// CBMC does not model the arithmetic, comparisons and most conversions of
// decimal floating-point types, and rejects them; see
// ansi-c/gcc_decimal_float_types1 for what it does support.
_Decimal64 d = 1.dd;
int i = 1;

int main(void)
{
#ifdef COMPARISON
  return d == 1.dd;
#elif defined(ARITHMETIC)
  d = d / 3;
#elif defined(CONVERSION)
  d = i;
#elif defined(CAST)
  return (int)d;
#elif defined(CONDITION)
  if(d)
    return 1;
#endif
  return 0;
}
