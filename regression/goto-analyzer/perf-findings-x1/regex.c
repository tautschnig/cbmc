#include <regex.h>
#include <stdio.h>

// compiles the same pattern for every line
static int matches(const char *line)
{
  regex_t re;
  if(regcomp(&re, "^([a-z]+)=([0-9]+)$", REG_EXTENDED) != 0)
    return 0;
  int r = regexec(&re, line, 0, NULL, 0) == 0;
  regfree(&re);
  return r;
}

// the same per line of the configuration, read once at start-up
static int read_config(const char *path)
{
  FILE *f = fopen(path, "r");
  if(f == NULL)
    return 0;
  char line[256];
  int comments = 0;
  while(fgets(line, sizeof(line), f) != NULL)
  {
    regex_t re;
    if(regcomp(&re, "^#", 0) != 0)
      break;
    comments += regexec(&re, line, 0, NULL, 0) == 0;
    regfree(&re);
  }
  fclose(f);
  return comments;
}

int main(void)
{
  int n = read_config("/etc/example.conf");
  char line[256];
  while(fgets(line, sizeof(line), stdin) != NULL)
    n += matches(line);
  printf("%d\n", n);
  return 0;
}
