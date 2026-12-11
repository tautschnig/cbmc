#include <sys/types.h>

#include <pwd.h>
#include <unistd.h>

// git.c's command table: one handler per command, run once per process
struct cmd_struct
{
  const char *cmd;
  int (*fn)(int, const char **, const char *);
  unsigned int option;
};

static int cmd_whoami(int argc, const char **argv, const char *prefix)
{
  struct passwd *pw = getpwuid(getuid());
  return pw == 0;
}

static int cmd_version(int argc, const char **argv, const char *prefix)
{
  return 0;
}

static struct cmd_struct commands[] = {
  {"whoami", cmd_whoami, 1},
  {"version", cmd_version, 0}};

// parse-options' subcommands (OPT_SUBCOMMAND)
typedef int parse_opt_subcommand_fn(int, const char **, const char *);

struct option
{
  int type;
  const char *long_name;
  void *value;
  parse_opt_subcommand_fn *subcommand_fn;
};

static int list_owner(int argc, const char **argv, const char *prefix)
{
  struct passwd *pw = getpwnam("git");
  return pw == 0;
}

static int set_owner(int argc, const char **argv, const char *prefix)
{
  return 0;
}

int parse_options(int argc, const char **argv, struct option *options);

int cmd_owner(int argc, const char **argv, const char *prefix)
{
  parse_opt_subcommand_fn *fn = 0;
  struct option options[] = {
    {1, "list", &fn, list_owner}, {1, "set", &fn, set_owner}, {0, 0, 0, 0}};
  argc = parse_options(argc, argv, options);
  return fn(argc, argv, prefix);
}

int run_builtin(int argc, const char **argv);

// a table of handlers without names (a vtable): its methods run per call
struct backend
{
  int (*lookup)(const char *name);
};

static int files_lookup(const char *name)
{
  return getpwnam("files") != 0;
}

struct backend files_backend = {files_lookup};

int main(int argc, const char **argv)
{
  for(unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
    (void)commands[i].cmd;
  return run_builtin(argc, argv);
}
