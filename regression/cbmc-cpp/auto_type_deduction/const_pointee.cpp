int main()
{
  int arr[2] = {1, 2};
  const int *cp = arr;
  auto q = cp;
  *q = 3;
  return 0;
}
