#include <sys/stat.h>

#include <dirent.h>
#include <dlfcn.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>

// xine's collect_plugins: the path of each plugin is built in the caller's
// buffer, through a pointer into it, from a directory entry
static void collect(char *path, char *stop, const char *dir)
{
  DIR *d = opendir(dir);
  struct dirent *entry;
  if(d == 0)
    return;
  while((entry = readdir(d)) != 0)
  {
    char *part = stop;
    *part++ = '/';
    strcpy(part, entry->d_name);
    void *handle = dlopen(path, RTLD_LAZY);
    if(handle != 0)
      dlclose(handle);
  }
  closedir(d);
}

// _x_scan_plugins: a loop over the plugin directories with one buffer
void scan(const char **dirs, int n)
{
  char *buffer = malloc(4096);
  for(int i = 0; i < n; i++)
  {
    char *q = buffer;
    memcpy(q, "/usr/lib", 9);
    collect(buffer, buffer + 8, dirs[i]);
  }
  free(buffer);
}

struct entry
{
  const char *name;
  struct entry *next;
};

static struct entry *plugins;

// libbfd's try_load_plugin: the parameter is replaced by the list entry
static int try_load(const char *name, struct entry *e)
{
  if(e != 0)
    name = e->name;
  void *handle = dlopen(name, RTLD_NOW);
  if(handle == 0)
    return 0;
  dlclose(handle);
  return 1;
}

// load_plugin: one dlopen per entry of the list
int load_all(void)
{
  for(struct entry *e = plugins; e != 0; e = e->next)
  {
    if(try_load(0, e))
      return 1;
  }
  return 0;
}

// a constant path copied into a heap buffer: the same library every time
int probe(int n)
{
  char *path = malloc(64);
  strcpy(path, "/usr/lib/libprobe.so");
  int found = 0;
  for(int i = 0; i < n; i++)
  {
    void *handle = dlopen(path, RTLD_NOW);
    if(handle != 0)
    {
      found++;
      dlclose(handle);
    }
  }
  free(path);
  return found;
}

struct request
{
  char user[32];
  int served;
};

// a write through the request pointer in the loop does not change the key
int serve(struct request *req, int n)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    req->served++;
    if(getpwnam(req->user) != 0)
      count++;
  }
  return count;
}

void log_message(const char *format, ...);

// a constant path in a heap buffer, logged when it is missing: the log call
// reads its variable arguments, it does not write the path
int count_present(int n)
{
  struct stat st;
  char *path = malloc(64);
  strcpy(path, "/etc/tool.conf");
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    if(stat(path, &st) == 0)
      count++;
    else
      log_message("%s: missing\n", path);
  }
  free(path);
  return count;
}
