// A loop whose condition compares decimal floating-point numbers, which
// the integer transition system does not represent.
#if defined(__GNUC__) && !defined(__clang__)
typedef _Decimal64 number;
#  define ONE 1.0DD
#else
typedef double number;
#  define ONE 1.0
#endif

void count(number limit)
{
  for(number d = 0; d < limit; d += ONE)
    ;
}

int main()
{
  return 0;
}
