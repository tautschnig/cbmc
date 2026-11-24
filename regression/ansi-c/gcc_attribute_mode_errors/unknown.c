// GCC rejects modes that it does not know or cannot emulate: "unable to
// emulate 'OI'". CBMC used to keep the type, whose width differs.
typedef int oi_t __attribute__((mode(OI)));

int main(void)
{
  return 0;
}
