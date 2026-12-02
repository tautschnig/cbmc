// Racy: thread locks s.b (through a struct S pointer that points at s.b),
// main locks s.a; both write x.
#include <pthread.h>
struct S
{
  pthread_mutex_t a;
  pthread_mutex_t b;
} s;
struct S *q;
int x;
void *t1(void *arg)
{
  pthread_mutex_lock(&q->a); // q->a is s.b
  x = x + 1;
  pthread_mutex_unlock(&q->a);
  return 0;
}
int main(void)
{
  pthread_mutex_init(&s.a, 0);
  pthread_mutex_init(&s.b, 0);
  q = (struct S *)((char *)&s + sizeof(pthread_mutex_t));
  pthread_t t;
  pthread_create(&t, 0, t1, 0);
  pthread_mutex_lock(&s.a);
  x = x + 1;
  pthread_mutex_unlock(&s.a);
  return 0;
}
