#include <string.h>
#include <unistd.h>

// F4: the text grows by strcat in every iteration
void join(char *text, const char **words, int n)
{
  for(int i = 0; i < n; i++)
    strcat(text, words[i]);
}

// S1: one byte per write
void emit(int fd, const char *text, size_t n)
{
  for(size_t i = 0; i < n; i++)
    write(fd, &text[i], 1);
}
