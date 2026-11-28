#include <stdlib.h>
#include <string.h>

// Small: the loop is over the command line.
int main(int argc, char **argv)
{
  char *command = malloc(1);
  size_t length = 0;
  command[0] = 0;
  for(int i = 1; i < argc; i++)
  {
    command = realloc(command, length + strlen(argv[i]) + 2);
    strcpy(command + length, argv[i]);
    length += strlen(argv[i]);
  }
  return command[0];
}

int getopt(int argc, char *const argv[], const char *optstring);
extern char *optarg;

// Small: the loop is over the options that getopt returns.
char *patterns(int argc, char **argv)
{
  char *keys = NULL;
  size_t length = 0;
  int c;
  while((c = getopt(argc, argv, "e:")) != -1)
  {
    size_t n = strlen(optarg);
    keys = realloc(keys, length + n + 1);
    memcpy(keys + length, optarg, n + 1);
    length += n;
  }
  return keys;
}
