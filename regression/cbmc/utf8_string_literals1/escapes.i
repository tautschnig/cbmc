// C11 6.4.5p4 and 6.4.4.4p9: an octal or hexadecimal escape sequence in a
// UTF-8 string literal denotes a single code unit (a byte), whereas a
// universal character name denotes a character, which is UTF-8 encoded.
int main(void)
{
  const char *s = u8"\xFF\200\u00FF\u20AC";
  __CPROVER_assert((unsigned char)s[0] == 0xFF, "hexadecimal escape");
  __CPROVER_assert((unsigned char)s[1] == 0x80, "octal escape");
  __CPROVER_assert((unsigned char)s[2] == 0xC3, "U+00FF in UTF-8");
  __CPROVER_assert((unsigned char)s[3] == 0xBF, "U+00FF in UTF-8");
  __CPROVER_assert((unsigned char)s[4] == 0xE2, "U+20AC in UTF-8");
  __CPROVER_assert((unsigned char)s[5] == 0x82, "U+20AC in UTF-8");
  __CPROVER_assert((unsigned char)s[6] == 0xAC, "U+20AC in UTF-8");
  __CPROVER_assert(s[7] == 0, "terminating zero");
  __CPROVER_assert(u8"\xFF"[0] == "\xFF"[0], "the same byte");
  return 0;
}
