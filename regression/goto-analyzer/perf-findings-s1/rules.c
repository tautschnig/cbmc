#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <unistd.h>

void handle(char c);

// a device polled until it answers: the loop ends when the read returns
// data, so it repeats the read only while there is nothing to read
static ssize_t device_read(int fd, unsigned char *buffer, size_t size, int ms)
{
  ssize_t got = 0;
  for(int left = ms / 10; left > 0 && got != -1; left--)
  {
    poll(NULL, 0, 10);
    got = read(fd, buffer, 8);
    if(got > 0)
      return got;
  }
  return -1;
}

// one answer of 8 bytes per command
void query_all(int fd, const unsigned char *commands, size_t n)
{
  unsigned char answer[8];
  for(size_t i = 0; i < n; i++)
  {
    write(fd, &commands[i], 1);
    device_read(fd, answer, sizeof answer, 1000);
  }
}

// a message per item to standard error, a byte at a time
static void report_problem(const char *text)
{
  while(*text != 0)
    fputc(*text++, stderr);
}

void check_items(const int *items, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    if(items[i] < 0)
      report_problem("negative\n");
  }
}

// a log file flushed per line
static FILE *log_file;

void open_log(const char *path)
{
  log_file = fopen(path, "a");
}

static void log_line(const char *line)
{
  fputs(line, log_file);
  fflush(log_file);
}

void process_lines(FILE *in)
{
  char line[256];
  while(fgets(line, sizeof line, in) != NULL)
    log_line(line);
}

// a flush of standard output or standard error per line
void echo_lines(FILE *in, int fd)
{
  char line[256];
  FILE *out = fd == 1 ? stdout : stderr;
  while(fgets(line, sizeof line, in) != NULL)
  {
    fputs(line, out);
    fflush(out);
  }
}
