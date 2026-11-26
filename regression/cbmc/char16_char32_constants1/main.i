// Preprocessed input (no headers), so that --arch works on any host.
// C11 6.4.4.4p9: u'x' has type char16_t (uint_least16_t, unsigned short) and
// U'x' has type char32_t (uint_least32_t, unsigned int), also where wchar_t
// is a signed type (int on x86_64).
int main(void)
{
  __CPROVER_assert(sizeof(u'x') == 2, "u'x' has type char16_t");
  __CPROVER_assert(sizeof(U'x') == 4, "U'x' has type char32_t");
  __CPROVER_assert(
    _Generic(u'x', unsigned short: 1, default: 0) == 1, "u'x' is char16_t");
  __CPROVER_assert(
    _Generic(U'x', unsigned int: 1, default: 0) == 1, "U'x' is char32_t");
  __CPROVER_assert(U'\xFFFFFFFF' > 0, "char32_t is unsigned");
  __CPROVER_assert(-u'\x1' < 0, "char16_t promotes to int");
  unsigned int u = U'\xFFFFFFFF';
  __CPROVER_assert(u == 0xFFFFFFFFu, "the value of U'x'");
  return 0;
}
