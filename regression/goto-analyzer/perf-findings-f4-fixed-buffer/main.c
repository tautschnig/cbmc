#include <stdlib.h>
#include <string.h>

// F4 string appends into a buffer that the loop overwrites from its start,
// or into an array of fixed size (breadth triage A: libksba's
// _ksba_asn_check_identifier, cdebconf's config_read). A library (no
// main): the parameters of the exported functions are input.

// An appending function with a body (the callee path of F4).
void append(char *buffer, const char *s)
{
  strcat(buffer, s);
}

// Dropped: the buffer is overwritten by strcpy in every iteration.
int check_names(const char **names, int n, const char *prefix)
{
  char name[129];
  int c = 0;
  for(int i = 0; i < n; i++)
  {
    strcpy(name, prefix);
    append(name, ".");
    append(name, names[i]);
    c += (int)strlen(name);
  }
  return c;
}

// Small: the lines are appended to an array of 8192 bytes.
int join_lines(const char **lines, int n)
{
  char line[8192];
  line[1] = 0;
  for(int i = 0; i < n; i++)
    append(line, lines[i]);
  return (int)strlen(line);
}

// Large: the pieces are appended to a buffer on the heap.
char *join(const char **pieces, int n, size_t total)
{
  char *result = malloc(total + 1);
  if(!result)
    return 0;
  result[0] = 0;
  for(int i = 0; i < n; i++)
    append(result, pieces[i]);
  return result;
}
