int g;

void set(int v)
{
  g = v;
}

int main()
{
  // The loop writes g only in its callee: the write set that DFCC infers
  // for it has g all the same.
  for(int i = 0; i < 10; i++)
    set(i);
  return 0;
}
