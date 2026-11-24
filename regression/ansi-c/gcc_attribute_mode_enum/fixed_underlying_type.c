// GCC ignores a mode attribute on an enumeration with a fixed underlying type
// ("type attributes ignored after type is already defined").
enum fx : short
{
  fxa
} __attribute__((mode(QI)));

int a[sizeof(enum fx) == sizeof(short) ? 1 : -1];

int main(void)
{
  return 0;
}
