// C11 6.4.5p4 and 6.4.4.4p9: an octal or hexadecimal escape sequence in a
// UTF-8 string literal denotes a single code unit (a byte), whereas a
// universal character name denotes a character, which is UTF-8 encoded.
_Static_assert(sizeof(u8"\xFF") == 2, "one byte");
_Static_assert(sizeof(u8"\377") == 2, "one byte");
_Static_assert(sizeof(u8"\x7F\x80") == 3, "two bytes");
_Static_assert(sizeof(u8"\u00FF") == 3, "U+00FF is two bytes");
_Static_assert(sizeof(u8"\u20AC") == 4, "U+20AC is three bytes");
_Static_assert(sizeof(u8"\U0001F600") == 5, "U+1F600 is four bytes");
_Static_assert(
  sizeof(u8"a"
         "\xFF") == 3,
  "concatenation");
_Static_assert(
  sizeof("\xFF"
         u8"\xFF") == 3,
  "concatenation");

int main(void)
{
  return 0;
}
