// C11 6.4.5p6: the elements of a UTF-8 string literal have type char, which
// is signed on x86_64
int main(void)
{
  __CPROVER_assert(u8"\xFF"[0] == -1, "char");
  __CPROVER_assert("a" u8"\xFF"[1] == -1, "char");
  return 0;
}
