#include <pthread.h>

struct point
{
  long x, y;
};

typedef struct point level1[2];
typedef level1 level2[2];
typedef level2 level3[2];
typedef level3 level4[2];
typedef level4 level5[2];
typedef level5 level6[2];
typedef level6 level7[2];
typedef level7 level8[2];
typedef level8 level9[2];
typedef level9 level10[2];
typedef level10 level11[2];
typedef level11 level12[2];
typedef level12 level13[2];
typedef level13 level14[2];

level14 a, b;

void *writer(void *arg)
{
  a[0][1][0][1][0][1][0][1][0][1][0][1][0][1].y = 1;
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, writer, 0);
  __CPROVER_array_copy(&a, &b);
  return 0;
}
