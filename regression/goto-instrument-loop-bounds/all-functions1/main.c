void count_up(unsigned n)
{
  for(unsigned i = 0; i < n; i++)
    ;
}

void nested(unsigned n)
{
  for(unsigned i = 0; i < n; i++)
    for(unsigned j = 0; j < i; j++)
      ;
}

int main()
{
  return 0;
}
