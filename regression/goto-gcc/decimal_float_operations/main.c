// Decimal floating-point arithmetic, comparisons and conversions compile;
// mixing decimal and binary floating-point operands (C23 6.3.1.8) and
// operators that require integer operands are errors, as with GCC.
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
#elif defined(MIXED)
  return d + 1.0 > 0;
#elif defined(SHIFT)
  return d << 1;
#endif
  return 0;
}
