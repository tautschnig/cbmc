#include <stdio.h>
#include <unistd.h>

void handle(const char *line);

// append each input line to a log, flush it and sync it
void append_lines(FILE *in, const char *path)
{
  FILE *log = fopen(path, "a");
  char line[256];
  if(log == NULL)
    return;
  while(fgets(line, sizeof line, in) != NULL)
  {
    fputs(line, log);
    fflush(log);
    fsync(fileno(log));
  }
  fclose(log);
}

// print each line and flush standard output
void print_lines(FILE *in)
{
  char line[256];
  while(fgets(line, sizeof line, in) != NULL)
  {
    fputs(line, stdout);
    fflush(stdout);
  }
}

// an interactive command loop
void command_loop(void)
{
  char line[256];
  for(;;)
  {
    fputs("> ", stdout);
    fflush(stdout);
    if(fgets(line, sizeof line, stdin) == NULL)
      break;
    handle(line);
  }
}

// a byte at a time to standard error, which has no buffer
void dump_to_stderr(FILE *in)
{
  int c;
  while((c = fgetc(in)) != EOF)
    fputc(c, stderr);
}

// a byte at a time to a stream with a buffer: not a candidate
void dump_to_file(FILE *in, FILE *out)
{
  int c;
  while((c = fgetc(in)) != EOF)
    fputc(c, out);
}

// a byte at a time to a stream without a buffer
void dump_unbuffered(FILE *in, const char *path)
{
  FILE *out = fopen(path, "w");
  int c;
  if(out == NULL)
    return;
  setvbuf(out, NULL, _IONBF, 0);
  while((c = fgetc(in)) != EOF)
    putc(c, out);
  fclose(out);
}

// a stream in memory: no system calls
void to_memory(FILE *in, char *buffer, size_t size)
{
  FILE *out = fmemopen(buffer, size, "w");
  char line[256];
  while(fgets(line, sizeof line, in) != NULL)
  {
    fputs(line, out);
    fflush(out);
  }
  fclose(out);
}
