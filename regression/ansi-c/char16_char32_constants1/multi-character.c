// C11 6.4.4.4p11: the value of a wide character constant with more than one
// character is implementation-defined; GCC uses the last one and warns
_Static_assert(L'ab' == L'b', "the last character");
_Static_assert(u'ab' == u'b', "the last character");
_Static_assert(U'ab' == U'b', "the last character");
_Static_assert(U'abcde' == U'e', "the last character");
_Static_assert(sizeof(u'ab') == 2, "type char16_t");

int main(void)
{
  return 0;
}
