// race on a[8]: GCC places z at offset 8 (the x86_64 ABI aligns _Complex
// double to 8), so main writes a[offsetof(struct p, z)] == a[8] while t
// writes a[8]. CBMC's front end folds the offsetof to 1 (it aligns
// _Complex double to 1), and the analysis takes a[1] and a[8] apart.
#include <pthread.h>
#include <stddef.h>
struct p
{
  char c;
  _Complex double z;
};
int a[16];
void *t(void *arg)
{
  a[8] = 1;
  return 0;
}
int main(void)
{
  pthread_t h;
  pthread_create(&h, 0, t, 0);
  a[offsetof(struct p, z)] = 2;
  return 0;
}
