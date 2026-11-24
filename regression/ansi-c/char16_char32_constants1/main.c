// C11 6.4.4.4p9: u'x' has type char16_t and U'x' has type char32_t, which
// are the same types as uint_least16_t and uint_least32_t (C11 7.28)
_Static_assert(sizeof(u'x') == 2, "u'x' has type char16_t");
_Static_assert(sizeof(U'x') == 4, "U'x' has type char32_t");
_Static_assert(
  _Generic(u'x', unsigned short: 1, default: 0),
  "char16_t is unsigned short");
_Static_assert(
  _Generic(U'x', unsigned int: 1, default: 0),
  "char32_t is unsigned int");
_Static_assert(u'x' == 'x' && U'x' == 'x', "the value is the code point");
_Static_assert(u'\xffff' > 0, "char16_t is unsigned");
_Static_assert(U'\xffffffff' > 0, "char32_t is unsigned");
_Static_assert(-u'\x1' < 0, "char16_t promotes to int");
_Static_assert(-U'\x1' > 0, "char32_t does not promote");
_Static_assert(sizeof(L'x') == sizeof(L""[0]), "L'x' has type wchar_t");

int main(void)
{
  return 0;
}
