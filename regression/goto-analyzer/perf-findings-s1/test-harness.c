#include <stddef.h>
#include <unistd.h>

// a test harness that writes a result byte per test case
void run_cases(int fd, const char *results, size_t n)
{
  for(size_t i = 0; i < n; i++)
    write(fd, &results[i], 1);
}
