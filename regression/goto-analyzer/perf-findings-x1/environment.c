#include <sys/types.h>

#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Ruby's rb_default_home_dir: the account is looked up only when HOME is
// not set
static const char *home_dir(void)
{
  const char *dir = getenv("HOME");
  if(!dir)
  {
    struct passwd *pw = getpwuid(getuid());
    return pw != 0 ? pw->pw_dir : "/";
  }
  return dir;
}

// the same with an empty value
static const char *cache_home(void)
{
  const char *dir = getenv("XDG_CACHE_HOME");
  if(dir == 0 || *dir == '\0')
  {
    struct passwd *pw = getpwuid(getuid());
    return pw != 0 ? pw->pw_dir : "/";
  }
  return dir;
}

// rb_find_file: expands `~` for every path of the load path
int count_home_paths(const char **paths, int n)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    if(paths[i][0] == '~' && strlen(home_dir()) > 1)
      count++;
    if(paths[i][0] == '%' && strlen(cache_home()) > 1)
      count++;
  }
  return count;
}

// the lookup is made when the variable is set: per item
int count_daemon_paths(const char **paths, int n)
{
  int count = 0;
  const char *user = getenv("USER");
  for(int i = 0; i < n; i++)
  {
    if(user != 0 && paths[i][0] == '/' && getpwnam("daemon") != 0)
      count++;
  }
  return count;
}
