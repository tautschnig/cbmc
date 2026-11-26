// GCC: "assignment of read-only variable"; CBMC used to drop the qualifiers
// of a declaration with a mode attribute.
const int __attribute__((mode(DI))) x = 1;

int main(void)
{
  x = 2;
  return 0;
}
