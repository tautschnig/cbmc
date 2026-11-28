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
