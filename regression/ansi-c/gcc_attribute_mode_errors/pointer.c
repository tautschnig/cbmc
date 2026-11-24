// GCC: "invalid pointer mode 'QI'"; CBMC used to fail an invariant for any
// mode attribute of a pointer declarator.
int *p __attribute__((mode(QI)));

int main(void)
{
  return 0;
}
