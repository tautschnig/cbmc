enum E
{
  A = 1,
  B = 2
};

int is_set(const enum E *p)
{
  return *p == A || *p == B;
}
