#include <sys/stat.h>

#include <stdio.h>
#include <string.h>

// a directory set at run time
static char repo_dir[256];

void set_repo(const char *dir)
{
  strncpy(repo_dir, dir, sizeof(repo_dir) - 1);
}

// a path built from the directory: not constant
static const char *repo_path(const char *name)
{
  static char buffer[512];
  snprintf(buffer, sizeof(buffer), "%s/%s", repo_dir, name);
  return buffer;
}

// a constant path through a helper
static const char *config_path(void)
{
  return "/etc/tool.conf";
}

int count_present(int n)
{
  struct stat st;
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    if(stat(repo_path("HEAD"), &st) == 0)
      count++;
    if(stat(config_path(), &st) == 0)
      count++;
  }
  return count;
}
