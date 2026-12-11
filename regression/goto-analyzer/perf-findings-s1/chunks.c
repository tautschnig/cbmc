#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

static FILE *text_out;

static void show(const char *text)
{
  fputs(text, text_out);
  fflush(text_out);
}

// the output of a child read in chunks of up to 8 KiB, flushed per chunk
void pipe_output(int fd)
{
  char buf[8192 + 1];
  ssize_t n;
  while((n = read(fd, buf, 8192)) > 0)
  {
    buf[n] = 0;
    show(buf);
  }
}

// a 4-byte length before each chunk of up to 4 KiB
void frame_chunks(FILE *in, int out)
{
  char buf[4096];
  size_t n;
  while((n = fread(buf, 1, sizeof buf, in)) > 0)
  {
    uint32_t length = (uint32_t)n;
    write(out, &length, sizeof length);
    write(out, buf, n);
  }
}

// a block of 8 KiB written and flushed per iteration
void save_blocks(FILE *out, const char (*blocks)[8192], size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    fwrite(blocks[i], 1, 8192, out);
    fflush(out);
  }
}

// a byte per element, from a buffer that is refilled now and then: per
// element
void copy_bytes(int in, int out, size_t n)
{
  char buf[8192];
  ssize_t fill = 0, pos = 0;
  for(size_t i = 0; i < n; i++)
  {
    if(pos == fill)
    {
      fill = read(in, buf, sizeof buf);
      pos = 0;
      if(fill <= 0)
        return;
    }
    write(out, &buf[pos++], 1);
  }
}

// chunks of 256 bytes, flushed per chunk: still small
void small_chunks(FILE *in, FILE *out)
{
  char buf[256];
  size_t n;
  while((n = fread(buf, 1, sizeof buf, in)) > 0)
  {
    fwrite(buf, 1, n, out);
    fflush(out);
  }
}
