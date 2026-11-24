// GCC: "cannot use mode 'SF' for enumerated types"
enum E
{
  A
} __attribute__((mode(SF)));

int main(void)
{
  return 0;
}
