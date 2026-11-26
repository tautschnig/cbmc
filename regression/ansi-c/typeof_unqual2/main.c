// Before C23, typeof_unqual is an ordinary identifier, while GCC (from
// version 14) and Clang (from version 19) accept __typeof_unqual__ and
// __typeof_unqual in all language modes.

int typeof_unqual;
const int c = 1;
__typeof_unqual__(c) x;
__typeof_unqual(c) y;

int main(void)
{
  x = typeof_unqual;
  y = x;
  return y;
}
