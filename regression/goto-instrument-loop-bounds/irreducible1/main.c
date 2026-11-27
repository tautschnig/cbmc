int nondet_int(void);

void irreducible(int n)
{
  int i = 0;
  if(nondet_int())
    goto inside;
  while(i < n)
  {
    i++;
  inside:
    i++;
  }
}

void reducible(int n)
{
  for(int i = 0; i < n; i++)
    ;
}

int main()
{
  return 0;
}
