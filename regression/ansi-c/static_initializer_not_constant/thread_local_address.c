__thread int t;
int *p = &t;
int main(void)
{
  return *p;
}
