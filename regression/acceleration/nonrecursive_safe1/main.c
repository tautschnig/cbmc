int main(void)
{
  unsigned int x = 0;
  unsigned int y = 1;

  while(x < 0x0fffffff)
  {
    // y does not depend on its value in the previous iteration
    y = x;
    x += 2;
  }

  assert(y + 2 == x);
}
