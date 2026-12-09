// A counted loop that the loop bound analysis bounds, unless its time
// limit for the function is used up before the analysis ends.
int count(int n)
{
  int s = 0;
  for(int i = 0; i < n; ++i)
    s += i;
  return s;
}

int main(void)
{
  return count(10);
}
