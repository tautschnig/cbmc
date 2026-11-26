typedef double _Complex number;
number z;
double get_real(void)
{
  __real__ z = 1.0;
  return __real__ z;
}
