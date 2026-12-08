// Frequency from clients. libical's icaltimezone_get_utc_offset() takes the
// process-wide changes_mutex for a short lookup on every call (here an
// array element instead of its binary search); the region has no expensive
// work, so its score was 0, but client packages convert times in loops
// through the exported icaltime_convert_to_zone(). With the clients
// (client-loops.tsv, made from other models' --perf-loop-callees lists)
// the region ranks by their number. A region of the same shape on a path
// that no client calls in a loop stays at 0.

typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);

struct change
{
  int year;
  int offset;
};

struct zone
{
  struct change changes[64];
  int n;
};

static pthread_mutex_t changes_mutex;

static int get_utc_offset(struct zone *zone, int year)
{
  pthread_mutex_lock(&changes_mutex);
  int offset = zone->changes[year % 64].offset;
  pthread_mutex_unlock(&changes_mutex);
  return offset;
}

int icaltime_convert_to_zone(int t, struct zone *from, struct zone *to)
{
  return t - get_utc_offset(from, t / 365) + get_utc_offset(to, t / 365);
}

static pthread_mutex_t dump_mutex;
static int dumps;

int icaltimezone_dump_count(void)
{
  pthread_mutex_lock(&dump_mutex);
  int n = dumps++;
  pthread_mutex_unlock(&dump_mutex);
  return n;
}
