#include <stddef.h>

size_t strlen(const char *s);
int toupper(int c);

// The loop writes s, but never a zero byte: the length does not change, which
// the bounded check over two consecutive iterations shows.
void upcase(char *s)
{
  for(size_t i = 0; i < strlen(s); i++)
    s[i] = toupper(s[i]);
}

// Negative: the result of strlen is what detects the modification.
void trim(char *s)
{
  while(strlen(s) > 0)
  {
    if(s[strlen(s) - 1] != ' ')
      break;
    s[strlen(s) - 1] = 0;
  }
}

// Negative: the loop may write a zero byte.
void cut_at_comma(char *s)
{
  for(size_t i = 0; i < strlen(s); i++)
    if(s[i] == ',')
      s[i] = 0;
}

int main(void)
{
  return 0;
}

int memcmp(const void *a, const void *b, size_t n);

// Negative: the result changes only once the string is long enough
// (".in.in"); the bounded check needs objects of more than 6 characters.
void strip_in_suffixes(char *s)
{
  while(strlen(s) >= 3 && memcmp(s + strlen(s) - 3, ".in", 3) == 0)
    s[strlen(s) - 3] = '\0';
}
