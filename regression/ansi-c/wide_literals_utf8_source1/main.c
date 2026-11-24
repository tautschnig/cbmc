// The source is UTF-8 encoded: a character such as é (U+00E9, the bytes C3 A9)
// or 😀 (U+1F600, F0 9F 98 80) is a single character in a wide, UTF-16 or
// UTF-32 character constant or string literal (C11 6.4.4.4p11, 6.4.5p6)
_Static_assert(L'é' == 0xE9, "U+00E9");
_Static_assert(u'é' == 0xE9, "U+00E9");
_Static_assert(U'é' == 0xE9, "U+00E9");
_Static_assert(U'😀' == 0x1F600, "U+1F600");
_Static_assert(sizeof(L"é") == 2 * sizeof(L""[0]), "one character");
_Static_assert(sizeof(u"é") == 4, "one code unit");
_Static_assert(sizeof(U"é") == 8, "one code unit");
_Static_assert(sizeof(U"a😀b") == 16, "three code units");
// UTF-16 encodes characters beyond U+FFFF as a surrogate pair
_Static_assert(sizeof(u"😀") == 6, "two code units");
_Static_assert(sizeof(u"a😀b") == 10, "four code units");
// GCC uses the last code unit (and warns) if a UTF-16 character constant
// needs two
_Static_assert(u'😀' == 0xDE00, "the low surrogate");

int main(void)
{
  return 0;
}
