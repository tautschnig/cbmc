// -x c makes g++ compile this file as C: new and class are keywords in C++,
// but not in C.
int new = 1;
int class = 2;

int main(void)
{
  return new + class - 3;
}
