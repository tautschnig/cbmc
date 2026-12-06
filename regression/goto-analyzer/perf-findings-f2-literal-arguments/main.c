#include <string.h>

// F2: a traversed object that is a parameter of an exported helper is weak
// evidence of a large object if every call in the model passes a short
// string literal (breadth triage A: shadow's strrcspn, gnupg2's
// trim_trailing_chars, inetutils' argcv_scan). A library (no main): the
// parameters of the exported functions are input.

// Small: the calls pass "-" and ".".
size_t strrcspn(const char *s, const char *reject)
{
  const char *p = s + strlen(s);
  while(p > s)
  {
    if(strchr(reject, *(p - 1)))
      break;
    p--;
  }
  return strlen(p);
}

// Small: the calls pass the string literal through a parameter of the
// caller.
int count_delims(const char *command, int len, const char *delim)
{
  int c = 0;
  for(int i = 0; i < len; i++)
    if(strchr(delim, command[i]))
      c++;
  return c;
}

int split(const char *command, int len, const char *delim)
{
  return count_delims(command, len, delim);
}

int names(const char *name)
{
  return (int)strrcspn(name, "-") + (int)strrcspn(name, ".") +
         split(name, (int)strlen(name), " \t");
}

// Large: one call passes something other than a literal.
int count_in(const char *text, int len, const char *set)
{
  int c = 0;
  for(int i = 0; i < len; i++)
    if(strchr(set, text[i]))
      c++;
  return c;
}

int uses(const char *text, const char *set)
{
  return count_in(text, (int)strlen(text), ",") +
         count_in(text, (int)strlen(text), set);
}
