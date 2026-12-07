// complex values as parameters and return values of functions
float _Complex square(float _Complex x)
{
  return x * x;
}

double _Complex conjugate(double _Complex z)
{
  return __real__ z - (__imag__ z) * 1.0i;
}

int main(void)
{
  float _Complex a = 1.0f + 2.0fi;
  float _Complex b = square(a);
  __CPROVER_assert(__real__ b == -3.0f && __imag__ b == 4.0f, "square");
  double _Complex c = conjugate(3.0 + 4.0i);
  __CPROVER_assert(__real__ c == 3.0 && __imag__ c == -4.0, "conjugate");
  return 0;
}
