// A client of the library of client-loops.c: it converts times in a loop
// (directly) and through a helper that a loop calls, dumps once and starts
// a thread. The loop-callee list names the library functions that it calls
// in loops, all functions without a body that it calls, and the thread
// start.

struct zone;
int icaltime_convert_to_zone(int t, struct zone *from, struct zone *to);
int icaltimezone_dump_count(void);
int icaltime_compare(int a, int b);
int pthread_create(void *, const void *, void *(*)(void *), void *);

static void *worker(void *zone)
{
  return zone;
}

static int later(int a, int b, struct zone *z)
{
  return icaltime_compare(icaltime_convert_to_zone(a, z, z), b);
}

int main(int argc, char **argv)
{
  struct zone *z = 0;
  int sum = 0;
  for(int i = 0; i < argc; ++i)
    sum += icaltime_convert_to_zone(i, z, z);
  for(int i = 0; i < argc; ++i)
    sum += later(i, sum, z);
  pthread_create(0, 0, worker, z);
  return sum + icaltimezone_dump_count();
}
