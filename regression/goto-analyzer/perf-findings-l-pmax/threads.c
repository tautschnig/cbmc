#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

// P-max: thread, process and CPU counts, and the bounds of clamps

struct slot
{
  long id;
  pthread_t tid;
  char name[48];
};

void *run(void *arg);

// --- not maxima (not reported) ---

// a thread count clamped by a maximum (dnsperf's `if(threads > max_qps)
// threads = max_qps`)
int max_qps = 100000;
int nthreads = 1;
struct slot *thread_info;

void dnsperf_setup(void)
{
  if(max_qps > 0 && nthreads > max_qps)
    nthreads = max_qps;
  thread_info = calloc(nthreads, sizeof(struct slot));
}

// the bound of a clamp in the else branch (zsv's max_cols)
struct desc_data
{
  unsigned int max_cols;
  unsigned int current_column_ix;
  unsigned int col_count;
  struct slot *columns;
};

void desc_row(struct desc_data *data)
{
  if(data->current_column_ix < data->max_cols)
    data->col_count = data->current_column_ix;
  else
    data->current_column_ix = data->max_cols;
  data->columns = calloc(data->col_count, sizeof(struct slot));
}

void desc_main(struct desc_data *data)
{
  data->max_cols = 32768;
  desc_row(data);
}

// a worker per slot, each started as a thread
int max_workers = 64;
struct slot *workers;

void start_worker(struct slot *w)
{
  pthread_create(&w->tid, NULL, run, w);
}

void workers_init(void)
{
  workers = calloc(max_workers, sizeof(struct slot));
  for(int i = 0; i < max_workers; ++i)
    start_worker(&workers[i]);
}

// a table of every PID, each probed with vfork (unhide's brute)
int maxpid = 4194304;
int *allpids;

void brute(void)
{
  allpids = malloc(sizeof(int) * maxpid);
  for(int i = 301; i < maxpid; i++)
  {
    int pid = vfork();
    if(pid == 0)
      _exit(0);
    allpids[i] = 0;
  }
}

// a number of processors (rt-tests' cpu_count, blktrace's max_cpus)
static int max_cpus = 64;
struct slot *per_cpu;
int max_threads_hint = 8;
struct slot *per_hint;

void cpus_init(void)
{
  max_cpus = sysconf(_SC_NPROCESSORS_CONF);
  per_cpu = calloc(max_cpus, sizeof(struct slot));
  max_threads_hint = sysconf(_SC_NPROCESSORS_ONLN);
  per_hint = calloc(max_threads_hint, sizeof(struct slot));
}

// --- maxima (reported) ---

// a descriptor limit raised to the header value (ckermit's z_maxchan: `if(x
// > z_maxchan) z_maxchan = x` is not a clamp)
int z_maxchan = 64;
struct slot *z_file;

void z_open(void)
{
  int x = sysconf(_SC_OPEN_MAX) - 8;
  if(x > z_maxchan)
    z_maxchan = x;
  z_file = calloc(z_maxchan + 1, sizeof(struct slot));
}

// thread slots preallocated, a thread started for the first free one
// (datum-gateway's assign_to_thread)
int max_threads = 8;
int active[64];
struct slot *datum_threads;

void datum_init(void)
{
  datum_threads = calloc(max_threads + 1, sizeof(struct slot));
}

void assign_to_thread(void)
{
  int tid = -1;
  for(int i = 0; i < max_threads; i++)
  {
    if(!active[i])
    {
      tid = i;
      break;
    }
  }
  if(tid >= 0)
    pthread_create(&datum_threads[tid].tid, NULL, run, &datum_threads[tid]);
}

int main(void)
{
  struct desc_data data;
  dnsperf_setup();
  desc_main(&data);
  workers_init();
  brute();
  cpus_init();
  z_open();
  datum_init();
  assign_to_thread();
  return 0;
}
