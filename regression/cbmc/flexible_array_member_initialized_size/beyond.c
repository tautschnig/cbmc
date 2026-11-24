struct foo
{
  int x;
  int y[];
};

struct foo a = {1, {2, 3, 4}};

int main(void)
{
  int *p = a.y;
  // the object holds three elements
  return p[3];
}
