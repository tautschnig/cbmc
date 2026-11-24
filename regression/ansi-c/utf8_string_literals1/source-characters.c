// Characters in the (UTF-8) source are copied to a UTF-8 string literal
_Static_assert(sizeof(u8"é") == 3, "U+00E9 is two bytes");
_Static_assert(sizeof(u8"€") == 4, "U+20AC is three bytes");
_Static_assert(sizeof(u8"€") == sizeof("€"), "the same bytes");

int main(void)
{
  return 0;
}
