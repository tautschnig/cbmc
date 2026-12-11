#include <sys/types.h>

#include <pwd.h>
#include <regex.h>
#include <stdlib.h>
#include <string.h>

int g_str_equal(const void *a, const void *b);

static char cached_name[64];
static struct passwd *cached_pw;

// a cache of the last account by name: a hit when the names compare equal
static struct passwd *lookup_cached(const char *name)
{
  if(cached_pw != 0 && strcmp(cached_name, name) == 0)
    return cached_pw;
  cached_pw = getpwnam(name);
  strncpy(cached_name, name, sizeof(cached_name) - 1);
  return cached_pw;
}

int count_known(const char **names, int n)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    if(lookup_cached(names[i]) != 0)
      count++;
  }
  return count;
}

struct regex_cache
{
  char *pattern;
  regex_t compiled;
};

static struct regex_cache last;

// a cache of the last pattern: g_str_equal is true when they are equal
static regex_t *compile_cached(const char *pattern)
{
  if(last.pattern != 0 && g_str_equal(last.pattern, pattern))
    return &last.compiled;
  regcomp(&last.compiled, pattern, 0);
  free(last.pattern);
  last.pattern = strdup(pattern);
  return &last.compiled;
}

int count_matches(const char *pattern, const char **lines, int n)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    if(regexec(compile_cached(pattern), lines[i], 0, 0, 0) == 0)
      count++;
  }
  return count;
}

// a comparison with a literal is no cache: nothing is filled
int count_daemons(const char **names, int n)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    if(strcmp(names[i], "root") != 0 && getpwnam("daemon") != 0)
      count++;
  }
  return count;
}
