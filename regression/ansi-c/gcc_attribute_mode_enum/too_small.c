// GCC rejects a mode that cannot represent all enumerators.
enum too_small
{
  A = -1,
  B = 128
} __attribute__((mode(QI)));

int main(void)
{
  return 0;
}
