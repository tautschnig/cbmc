#include <sys/resource.h>

#include <stdlib.h>
#include <unistd.h>

// a connection slot per possible descriptor
struct conn
{
  int fd;
  int state;
  char *buffer;
  long last;
  void *ssl;
  struct conn *next;
};

struct slot
{
  long id;
  void *data;
};

struct worker
{
  int id;
  void *queue;
  long jobs;
};

// configured maxima: the defaults are the initial values
int max_clients = 32768;
int max_workers = 16;

struct conn *conns;
struct slot *slots;
void **by_fd;
struct conn *clients;
struct worker *workers;
char **lines;
char *scratch;

struct scheme
{
  struct scheme *next;
  int id;
};
struct scheme *schemes;

void init(void)
{
  // getdtablesize() in the count of an array
  conns = calloc(getdtablesize(), sizeof(struct conn));
  // sysconf(_SC_OPEN_MAX) in a product
  long open_max = sysconf(_SC_OPEN_MAX);
  slots = malloc(open_max * sizeof(struct slot));
  // RLIMIT_NOFILE as the bound of a loop that allocates per slot
  struct rlimit rl;
  getrlimit(RLIMIT_NOFILE, &rl);
  by_fd = malloc(rl.rlim_cur * sizeof(void *));
  for(rlim_t i = 0; i < rl.rlim_cur; ++i)
    by_fd[i] = malloc(128);
  // a configured maximum: two arrays of the same function, one finding
  clients = calloc(max_clients, sizeof(struct conn));
  lines = calloc(max_clients, sizeof(char *));
  workers = calloc(max_workers, sizeof(struct worker));
}

void parse_options(int argc, char **argv)
{
  // a size from the command line: not a maximum
  if(argc > 1)
    scratch = malloc(atoi(argv[1]));
  // a loop over a list: not a maximum
  for(struct scheme *s = schemes; s != NULL; s = s->next)
    s->id = 0;
  if(argc > 2)
    max_clients = atoi(argv[2]);
}

int main(int argc, char **argv)
{
  parse_options(argc, argv);
  init();
  return 0;
}
