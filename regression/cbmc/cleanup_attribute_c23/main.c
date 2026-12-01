#include <assert.h>

static int trace[8];
static int trace_length;

static void record(int *p)
{
  trace[trace_length++] = *p;
}

static void scopes(void)
{
  // applies to all declarators
  [[gnu::cleanup(record)]] int a = 1, b = 2;
  // applies to this declarator only
  int c [[gnu::cleanup(record)]] = 3, d = 4;
  [[__gnu__::__cleanup__(record)]] int e = 5;
  // together with other attributes, also over several lines
  [[maybe_unused, gnu::cleanup(record)]] int f = 6;
  // clang-format off
  [[gnu::cleanup(record), maybe_unused,
    gnu::unused]] int g = 7;
  // clang-format on
  // not an attribute
  [[deprecated("gnu::cleanup(record)")]] int h = 8;
}

int main(void)
{
  scopes();
  assert(trace_length == 6);
  assert(trace[0] == 7 && trace[1] == 6 && trace[2] == 5);
  assert(trace[3] == 3 && trace[4] == 2 && trace[5] == 1);

  trace_length = 0;
  for([[gnu::cleanup(record)]] int i = 10; i < 12; i++)
    ;
  assert(trace_length == 1 && trace[0] == 12);
  return 0;
}
