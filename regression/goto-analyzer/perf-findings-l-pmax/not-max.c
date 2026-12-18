#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// P-max: which variables named like a maximum are configured maxima

struct slot
{
  long id;
  void *data;
  char name[48];
};

// --- configured maxima (reported) ---

// a configuration table with the member's address and a default
// (datum-gateway's datum_conf.c)
struct gateway_config
{
  int stratum_max_threads;
  int listen_port;
};
struct gateway_config gateway_config;

struct conf_item
{
  const char *name;
  int *ptr;
  int default_int;
};
struct conf_item conf_items[] = {
  {"max_threads", &gateway_config.stratum_max_threads, 8},
  {"listen_port", &gateway_config.listen_port, 23334}};

struct app
{
  int max_threads;
  struct slot *threads;
};
struct app the_app;

void gateway_server(void)
{
  the_app.max_threads = gateway_config.stratum_max_threads;
  the_app.threads = calloc(the_app.max_threads + 1, sizeof(struct slot));
}

// an initial value with a cast (libwandio's `unsigned int max_buffers =
// 50`)
unsigned int max_buffers = 50;
struct slot *buffers;

void reader_open(void)
{
  buffers = malloc(sizeof(struct slot) * max_buffers);
}

// a member set from a parameter, with constants at the calls (maqview's
// createViewServer(..., 6))
struct view_server
{
  int v_max;
  struct slot *srcs;
};

struct view_server *create_view_server(int max_conns)
{
  struct view_server *server = malloc(sizeof(struct view_server));
  server->v_max = max_conns;
  server->srcs = malloc(sizeof(struct slot) * server->v_max);
  return server;
}

// a member set by an option function (genometools' gt_option_new_uword)
struct tagerator_arguments
{
  unsigned long maxintervalwidth;
};
struct tagerator_arguments tagerator_arguments;
void option_new_uword(const char *name, unsigned long *value);
struct slot *intervals;

void tagerator_register(void)
{
  option_new_uword("maxocc", &tagerator_arguments.maxintervalwidth);
}

void tagerator_run(void)
{
  intervals = calloc(tagerator_arguments.maxintervalwidth, sizeof(struct slot));
}

// --- not maxima (not reported) ---

// the longest record of the input (dascrubber's nmax, glam2's max_seqlen)
int maxlen;
struct slot *cover;

void histogram_cover(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    int len = atoi(line);
    if(len > maxlen)
      maxlen = len;
  }
  cover = calloc(maxlen + 1, sizeof(struct slot));
}

// a parser's output parameter (tree-puzzle's readsequencefile(..., &Maxspc))
int Maxspc;
void read_sequence_file(FILE *f, int *species);
struct slot *taxa;

void puzzle_init(FILE *f)
{
  read_sequence_file(f, &Maxspc);
  taxa = calloc(Maxspc, sizeof(struct slot));
}

// a pointer (gas's buffer_limit, the end of the input buffer)
char *buffer_limit;
char *buffer_start;
struct slot **macro_args;

void read_source(void)
{
  macro_args =
    calloc((unsigned long)(buffer_limit - buffer_start), sizeof(struct slot *));
}

// a retry count with a default (freshclam's maxAttempts)
int maxAttempts = 3;
struct slot *last_attempt;

void query_database(void)
{
  for(int attempt = 1; attempt <= maxAttempts; ++attempt)
  {
    struct slot *s = malloc(sizeof(struct slot));
    s->id = attempt;
    last_attempt = s;
  }
}

// a byte limit with a default (nginx's sendfile_max_chunk)
struct core_loc_conf
{
  unsigned long sendfile_max_chunk;
};
struct core_loc_conf core_conf;
struct slot **chunk_bufs;

void merge_loc_conf(void)
{
  core_conf.sendfile_max_chunk = 2097152;
}

void send_chain(void)
{
  chunk_bufs = calloc(core_conf.sendfile_max_chunk, sizeof(struct slot *));
}

// the initial capacity of a growable array (subread's init_max_event_number,
// copied into a capacity that grows by 1.6 when full)
struct indel_config
{
  unsigned int init_max_event_number;
};
struct indel_config indel_config;
struct indel_context
{
  unsigned int total_events;
  unsigned int current_max_event_number;
  struct slot *events;
};
struct indel_context indel_context;

void init_global_context(void)
{
  indel_config.init_max_event_number = 70000;
}

void init_indel_tables(void)
{
  indel_context.current_max_event_number = indel_config.init_max_event_number;
  indel_context.events =
    malloc(sizeof(struct slot) * indel_context.current_max_event_number);
}

void add_event(void)
{
  if(indel_context.total_events >= indel_context.current_max_event_number)
  {
    indel_context.current_max_event_number *= 1.6;
    indel_context.events = realloc(
      indel_context.events,
      sizeof(struct slot) * indel_context.current_max_event_number);
  }
  indel_context.total_events++;
}

// a capacity that grows by a single-precision factor (`n * 1.5f`): the
// factor is compared with 1 in its own format
struct vec
{
  unsigned int max_items;
  unsigned int n;
  struct slot *items;
};
struct vec vec;

void vec_init(void)
{
  vec.max_items = 32;
  vec.items = malloc(sizeof(struct slot) * vec.max_items);
}

void vec_push(void)
{
  if(vec.n >= vec.max_items)
  {
    vec.max_items = vec.max_items * 1.5f;
    vec.items = realloc(vec.items, sizeof(struct slot) * vec.max_items);
  }
  vec.n++;
}

// a capacity doubled through a pointer (libcgroup's `*max *= 2` with
// `max = &MAX_CGROUPS`)
unsigned int MAX_CGROUPS = 64;
unsigned int MAX_TEMPLATES = 64;
struct slot *cgroup_table;
struct slot *template_table;
unsigned int cgroup_index;
unsigned int template_index;

void parse_config(void)
{
  cgroup_table = calloc(MAX_CGROUPS, sizeof(struct slot));
  template_table = calloc(MAX_TEMPLATES, sizeof(struct slot));
}

void insert_cgroup(int templates)
{
  unsigned int *max = templates ? &MAX_TEMPLATES : &MAX_CGROUPS;
  unsigned int *index = templates ? &template_index : &cgroup_index;
  struct slot **table = templates ? &template_table : &cgroup_table;
  if(*index >= *max - 1)
  {
    *max *= 2;
    *table = realloc(*table, *max * sizeof(struct slot));
  }
  (*index)++;
}

// the environment's option string (libwandio's LIBTRACEIO=buffers=N)
void parse_options(const char *option)
{
  if(option != NULL)
    max_buffers = atoi(option);
}

int main(int argc, char **argv)
{
  parse_options(getenv("BUFFERS"));
  tagerator_register();
  init_global_context();
  merge_loc_conf();
  gateway_server();
  reader_open();
  create_view_server(6);
  tagerator_run();
  histogram_cover(stdin);
  puzzle_init(stdin);
  read_source();
  query_database();
  send_chain();
  init_indel_tables();
  add_event();
  vec_init();
  vec_push();
  parse_config();
  insert_cgroup(argc > 2);
  return 0;
}
