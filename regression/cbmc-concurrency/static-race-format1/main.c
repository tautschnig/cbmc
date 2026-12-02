// printf's %n conversion writes the number of characters printed into g, in
// both threads.
#include <pthread.h>
#include <stdio.h>
int g;
void *f(void *a)
{
  printf("ab%n\n", &g);
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  printf("abc%n\n", &g);
  return 0;
}
