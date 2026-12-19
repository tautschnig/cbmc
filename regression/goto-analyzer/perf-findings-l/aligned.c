#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// foobillardplus' text objects (src/textobj.h with vmath.h built with
// VMATH_SINGLE_PRECISION): a 4-byte float aligned to 16 bytes takes 16
// bytes in the struct, so sorting by alignment leaves 12 bytes after each
typedef __attribute__((aligned(16))) float VMfloat;

struct text_object
{
  int tex_id;
  int quad_id;
  VMfloat height;
  VMfloat quad_w;
  VMfloat quad_h;
  char str[256];
  char fontname[256];
  int is_3D;
  int obj3D_id;
  VMfloat obj3D_w;
  VMfloat obj3D_h;
  VMfloat depth3D;
  int ppspline3D;
};

// two aligned floats take 32 bytes in any order: the sum of the member
// sizes rounded up (16) is no size this struct can have
struct pair
{
  VMfloat x;
  VMfloat y;
  int flags;
};

struct text_object *texts;
struct pair *pairs;

int main(void)
{
  char line[256];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    struct text_object *t = malloc(sizeof(struct text_object));
    strcpy(t->str, line);
    t->tex_id = 1;
    texts = t;
    struct pair *p = malloc(sizeof(struct pair));
    p->flags = line[0];
    pairs = p;
  }
  return 0;
}
