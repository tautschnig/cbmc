#include <pthread.h>
#include <pwd.h>
#include <regex.h>

// compiled once per process by pthread_once
static regex_t name_re;
static pthread_once_t name_once = PTHREAD_ONCE_INIT;

static void compile_name_re(void)
{
  regcomp(&name_re, "^[a-z_][a-z0-9_-]*$", REG_EXTENDED | REG_NOSUB);
}

int valid_name(const char *name)
{
  pthread_once(&name_once, compile_name_re);
  return regexec(&name_re, name, 0, 0, 0) == 0;
}

// looked up once per process in a region of g_once_init_enter
int g_once_init_enter_pointer(void *location);
void g_once_init_leave_pointer(void *location, void *value);

static struct passwd *entry;

static struct passwd *user_entry(void)
{
  if(g_once_init_enter_pointer(&entry))
  {
    struct passwd *pw = getpwnam("nobody");
    g_once_init_leave_pointer(&entry, pw);
  }
  return entry;
}

const char *user_name(void)
{
  return user_entry()->pw_name;
}

// per call: not lazy
const char *user_name_uncached(void)
{
  struct passwd *pw = getpwnam("nobody");
  return pw != 0 ? pw->pw_name : 0;
}
