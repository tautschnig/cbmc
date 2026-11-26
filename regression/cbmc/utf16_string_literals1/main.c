#include <assert.h>

int main(void)
{
  // C11 6.4.5p6: UTF-16 string literals encode characters beyond U+FFFF as
  // surrogate pairs; escape sequences denote single code units
  const unsigned short s[] = u"a\U0001F600\u00E9\xFFFF";
  assert(sizeof(s) == 6 * 2);
  assert(s[0] == 'a');
  assert(s[1] == 0xD83D);
  assert(s[2] == 0xDE00);
  assert(s[3] == 0xE9);
  assert(s[4] == 0xFFFF);
  assert(s[5] == 0);
  // UTF-32 string literals have one code unit per character
  const unsigned int t[] = U"a\U0001F600";
  assert(sizeof(t) == 3 * 4);
  assert(t[1] == 0x1F600);
  return 0;
}
