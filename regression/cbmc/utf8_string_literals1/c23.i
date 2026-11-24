// C23 6.4.5p6: the elements of a UTF-8 string literal have type char8_t,
// which is unsigned char (C23 7.30), also where char is signed (x86_64)
const unsigned char *g = u8"\xFF";
char c[] = u8"\xFF";
int main(void)
{
  __CPROVER_assert(u8"\xFF"[0] == 255, "unsigned char");
  __CPROVER_assert(u8"a" "\xFF"[1] == 255, "unsigned char");
  __CPROVER_assert("a" u8"\xFF"[1] == 255, "unsigned char");
  __CPROVER_assert(g[0] == 255, "unsigned char");
  __CPROVER_assert(c[0] == -1, "char is signed");
  return 0;
}
