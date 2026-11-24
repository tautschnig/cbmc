// As with gcc, the last of -fsigned-char and -funsigned-char takes effect.
_Static_assert((char)-1 > 0, "char is unsigned");

int main(void)
{
  return 0;
}
