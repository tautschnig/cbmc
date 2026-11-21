int main(void)
{
  __CPROVER_bool b;
  unsigned int x = 0;
  int y = 0;

  while(x < 0x0fffffff)
  {
    // a type cast from a non-bit-vector type
    y = (int)b;
    x += 2;
  }

  assert(x % 2);
}
