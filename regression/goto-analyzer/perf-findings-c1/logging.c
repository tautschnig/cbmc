// Logging locks: librist's rist_log_priv3() holds the global logging lock
// around the log output (a callback, fputs, or a send to a log server),
// sane-airscan's log_message() around a write to its log file; the output
// is what the lock serialises, so the region ranks down. A write-ahead log
// lock held across write() and fsync() is not a logging lock in this sense,
// nor is a lock named otherwise.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;
typedef struct file FILE;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int fputs(const char *, FILE *);
long sendto(int, const void *, size_t, int, const void *, unsigned);
long write(int, const void *, size_t);
int fsync(int);

struct logging_settings
{
  pthread_mutex_t global_logs_lock;
  void (*log_cb)(const char *);
  FILE *log_stream;
  int log_socket;
};

static struct logging_settings global_logging_settings;

void rist_log_priv3(const char *text, size_t n)
{
  pthread_mutex_lock(&global_logging_settings.global_logs_lock);
  if(global_logging_settings.log_cb)
    global_logging_settings.log_cb(text);
  else if(global_logging_settings.log_stream)
    fputs(text, global_logging_settings.log_stream);
  else
    sendto(global_logging_settings.log_socket, text, n, 0, 0, 0);
  pthread_mutex_unlock(&global_logging_settings.global_logs_lock);
}

// sane-airscan's log_message(): a write to the log file under log_mutex
static pthread_mutex_t log_mutex;
static int log_fd;

void log_message(const char *text, size_t n)
{
  pthread_mutex_lock(&log_mutex);
  write(log_fd, text, n);
  pthread_mutex_unlock(&log_mutex);
}

// a write-ahead log: the write and the flush are the work
static pthread_mutex_t wal_log_lock;
static int wal_fd;

void wal_append(const char *record, size_t n)
{
  pthread_mutex_lock(&wal_log_lock);
  write(wal_fd, record, n);
  fsync(wal_fd);
  pthread_mutex_unlock(&wal_log_lock);
}

// the same output under a lock that is not named for logging
static pthread_mutex_t table_lock;
static FILE *table_stream;

void table_dump(const char *text)
{
  pthread_mutex_lock(&table_lock);
  fputs(text, table_stream);
  pthread_mutex_unlock(&table_lock);
}
