#include <pthread.h>
struct s
{
  int a;
};
struct s *g;
void *thr(void *arg)
{
  g->a = 1;
  return 0;
}
void publish(struct s *d)
{
  g = d;
}
int main(void)
{
  struct s data;
  publish(&data);
  pthread_t id;
  pthread_create(&id, 0, thr, 0);
  data.a = 2;
  pthread_join(id, 0);
  return 0;
}
