int main(void)
{
  unsigned int x = 0;
  unsigned int y = 0;
  unsigned int z = 0;

  while(x < 0x0fffffff)
  {
    // z is assigned the value y had in the previous iteration
    z = y;
    y = x;
    x += 2;
  }

  assert(x == 2 || z + 4 == x);
}
