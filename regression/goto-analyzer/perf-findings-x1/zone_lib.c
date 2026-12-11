#include <sys/stat.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct zone
{
  char *name;
};

struct zone *zone_make(const char *name);

// three system calls on constant paths
static char *zone_identifier(void)
{
  struct stat buf;
  char target[256];
  if(lstat("/etc/localtime", &buf) != 0)
    return NULL;
  ssize_t n = readlink("/etc/localtime", target, sizeof(target) - 1);
  if(n < 0)
    return NULL;
  target[n] = 0;
  if(stat("/usr/share/zoneinfo", &buf) != 0)
    return NULL;
  return strdup(target);
}

// no cache: the system calls run on every call
struct zone *zone_new_local(void)
{
  char *id = zone_identifier();
  struct zone *z = zone_make(id);
  free(id);
  return z;
}

// a cache: the system calls run once
static struct zone *local_zone;

struct zone *zone_new_local_cached(void)
{
  if(local_zone != NULL)
    return local_zone;
  char *id = zone_identifier();
  local_zone = zone_make(id);
  free(id);
  return local_zone;
}

// the number of processors per call
long worker_count(void)
{
  return sysconf(_SC_NPROCESSORS_ONLN);
}

// a constant sysconf value: no system call
long page_size(void)
{
  return sysconf(_SC_PAGESIZE);
}
