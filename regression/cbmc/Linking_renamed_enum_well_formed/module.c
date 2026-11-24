enum E
{
  E_A = 1
};

int module_get(void)
{
  enum E e = E_A;
  return e;
}
