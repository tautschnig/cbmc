// GCC: "unable to emulate 'OI'"; CBMC used to keep the natural
// underlying type.
enum G
{
  P,
  Q
} __attribute__((mode(OI)));

int main(void)
{
  return 0;
}
