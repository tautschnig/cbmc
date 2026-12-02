// CBMC's C front end gives _Complex types alignment 1 (x86_64 ABI and
// GCC: _Complex double 8), so it puts `z` at offset 1 instead of 8. Two
// views of one union: the thread writes a.z (bytes 8-23 in the real
// layout, 1-16 in CBMC's), main writes b.flag (byte 20): the same byte.
#include <pthread.h>
#include <stddef.h>
struct msg_a
{
  char tag;
  _Complex double z;
};
struct msg_b
{
  char tag;
  char pad[19];
  char flag;
};
union msg
{
  struct msg_a a;
  struct msg_b b;
} m;
void *f(void *arg)
{
  m.a.z = 1.0;
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  m.b.flag = 1;
  pthread_join(t, 0);
  return (int)offsetof(struct msg_a, z);
}
