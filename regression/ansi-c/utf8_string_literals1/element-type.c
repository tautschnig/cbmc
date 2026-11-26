#if __STDC_VERSION__ > 201710L
// C23 6.4.5p6: the elements of a UTF-8 string literal have type char8_t,
// which is unsigned char (C23 7.30), also where char is signed
_Static_assert(
  _Generic(&u8"a"[0], unsigned char *: 1, default: 0),
  "unsigned char");
_Static_assert(
  _Generic(
    &u8"a"
     "b"[0],
    unsigned char *: 1,
    default: 0),
  "unsigned char");
_Static_assert(
  _Generic(
    &"a"
     u8"b"[0],
    unsigned char *: 1,
    default: 0),
  "unsigned char");
unsigned char a[] = u8"\xFF";
_Static_assert(sizeof(a) == 2, "an array of unsigned char");
#else
// C11 6.4.5p6: the elements of a UTF-8 string literal have type char
_Static_assert(_Generic(&u8"a"[0], char *: 1, default: 0), "char");
#endif
_Static_assert(sizeof(u8"a"[0]) == 1, "a single byte");
// C23 6.7.10p15: a UTF-8 string literal may initialize an array of char
char c[] = u8"\xFF";
_Static_assert(sizeof(c) == 2, "an array of char");

int main(void)
{
  return 0;
}
