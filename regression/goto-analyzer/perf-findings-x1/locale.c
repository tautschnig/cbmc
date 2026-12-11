#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// save, switch to "C" and restore around strtod: tier C
static double parse_c(const char *s)
{
  char *saved = strdup(setlocale(LC_NUMERIC, NULL));
  setlocale(LC_NUMERIC, "C");
  double d = strtod(s, NULL);
  setlocale(LC_NUMERIC, saved);
  free(saved);
  return d;
}

// newlocale of "C" is cheap
static double parse_l(const char *s)
{
  locale_t c = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
  double d = strtod_l(s, NULL, c);
  freelocale(c);
  return d;
}

// newlocale of a named locale per number: tier A
static double parse_named(const char *s)
{
  locale_t c = newlocale(LC_ALL_MASK, "C.UTF-8", (locale_t)0);
  double d = strtod_l(s, NULL, c);
  freelocale(c);
  return d;
}

int main(void)
{
  char line[256];
  double sum = 0;
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    sum += parse_c(line);
    sum += parse_l(line);
    sum += parse_named(line);
  }
  printf("%f\n", sum);
  return 0;
}
