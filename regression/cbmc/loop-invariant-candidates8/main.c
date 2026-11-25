#include <stdio.h>

int n = 0;

int main(int argc, char *argv[])
{
  if(argc == 2)
    sscanf(argv[1], "%d", &n);
  for(int i = 0; i < 3; i++)
    n = n + 0;
  return 0;
}
