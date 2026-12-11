#include <regex.h>

__attribute__((__noreturn__)) void die(const char *format, ...);

// compiles a pattern only to report an error and exit
static void report_bad(const char *line)
{
  regex_t re;
  regcomp(&re, "^[[:space:]]*$", 0);
  die("bad line: %s", line);
}

int check_lines(const char **lines, int n)
{
  for(int i = 0; i < n; i++)
  {
    if(lines[i][0] == '#')
      report_bad(lines[i]);
  }
  return 0;
}
