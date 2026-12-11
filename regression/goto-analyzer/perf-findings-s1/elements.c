#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

struct record
{
  char name[48];
  uint64_t id;
  uint64_t size;
};

static void put_u32(int fd, uint32_t value)
{
  write(fd, &value, sizeof value);
}

// one write of 4 bytes per element
void save_values(int fd, const uint32_t *values, size_t n)
{
  for(size_t i = 0; i < n; i++)
    write(fd, &values[i], sizeof values[i]);
}

// the same through a callee
void save_values_through_callee(int fd, const uint32_t *values, size_t n)
{
  for(size_t i = 0; i < n; i++)
    put_u32(fd, values[i]);
}

// one record of 64 bytes per element
void save_records(int fd, const struct record *records, size_t n)
{
  for(size_t i = 0; i < n; i++)
    write(fd, &records[i], sizeof records[i]);
}

// four bytes of a header, one at a time, in a loop of four iterations
void save_header(int fd, const unsigned char header[4])
{
  for(int i = 0; i < 4; i++)
    write(fd, &header[i], 1);
}

// a header of 4 bytes per element, one byte at a time: the element loop
// repeats the writes
void save_headers(int fd, const unsigned char (*headers)[4], size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    for(int j = 0; j < 4; j++)
      write(fd, &headers[i][j], 1);
  }
}

// pages of 4096 bytes: not a candidate
void save_pages(int fd, const char *pages, size_t n)
{
  for(size_t i = 0; i < n; i++)
    write(fd, pages + i * 4096, 4096);
}
