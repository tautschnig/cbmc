// Set-up paths of a library (no main: functions with external linkage are
// entry points): work under a global lock in functions that open, create,
// load or register an object, or install signal handlers, runs once per
// object and ranks down; so do helpers that only such functions call. A
// function named for what it returns (g_time_zone_new_local) or a helper
// also called per request is not set-up.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int open(const char *, int);
long read(int, void *, size_t);
int sigaction(int, const void *, void *);

static pthread_mutex_t slaves_mutex;

// alsa-lib's snd_pcm_share_open: the slave is opened under the list mutex
int snd_pcm_share_open(const char *name)
{
  pthread_mutex_lock(&slaves_mutex);
  int fd = open(name, 0);
  pthread_mutex_unlock(&slaves_mutex);
  return fd;
}

// evolution-data-server's ebsql_new_internal, through e_book_sqlite_new_full
static pthread_mutex_t dbcon_lock;

static int ebsql_new_internal(const char *path)
{
  pthread_mutex_lock(&dbcon_lock);
  int fd = open(path, 0);
  pthread_mutex_unlock(&dbcon_lock);
  return fd;
}

int e_book_sqlite_new_full(const char *path)
{
  return ebsql_new_internal(path);
}

// gnome-keyring's dotlock_create_unix and FreeRDP's signal handlers
static pthread_mutex_t all_lockfiles_mutex;

int dotlock_create_unix(const char *name)
{
  pthread_mutex_lock(&all_lockfiles_mutex);
  int fd = open(name, 0);
  pthread_mutex_unlock(&all_lockfiles_mutex);
  return fd;
}

static pthread_mutex_t signal_handler_lock;

int freerdp_handle_signals(void)
{
  pthread_mutex_lock(&signal_handler_lock);
  int r = sigaction(2, 0, 0);
  pthread_mutex_unlock(&signal_handler_lock);
  return r;
}

// not set-up: GLib's g_time_zone_new_local runs per time formatting
static pthread_mutex_t tz_local_lock;

int g_time_zone_new_local(void)
{
  pthread_mutex_lock(&tz_local_lock);
  int fd = open("/etc/localtime", 0);
  pthread_mutex_unlock(&tz_local_lock);
  return fd;
}

// a helper of an open function that a read also calls
static pthread_mutex_t config_lock;

static void config_update(char *buffer)
{
  pthread_mutex_lock(&config_lock);
  int fd = open("/etc/asound.conf", 0);
  read(fd, buffer, 16);
  pthread_mutex_unlock(&config_lock);
}

int snd_ctl_open(char *buffer)
{
  config_update(buffer);
  return 0;
}

int snd_ctl_read(char *buffer)
{
  config_update(buffer);
  return 1;
}
