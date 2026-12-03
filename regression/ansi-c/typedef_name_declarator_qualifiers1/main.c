// A declarator may reuse the name of a typedef, as dav1d's
// fix_int_mv_precision(mv *const mv) does. The qualifiers after '*' are
// those of the pointer, not of the type that it points to.
typedef struct mv
{
  short y, x;
} mv;

static void fix_int_mv_precision(mv *const mv)
{
  mv->x = (mv->x - (mv->x >> 15) + 3) & ~7U;
}

typedef int T;

void parameter(T *const T)
{
  *T = 1;
}

int x;

void local(void)
{
  T *const T = &x;
  *T = 2;
}

void parenthesized(void)
{
  T *const(T) = &x;
  *T = 3;
}

void pointer_to_pointer(void)
{
  T *p = &x;
  T *const *const T = &p;
  **T = 4;
}

int main(void)
{
  mv m = {0, 9};
  fix_int_mv_precision(&m);
  parameter(&x);
  local();
  parenthesized();
  pointer_to_pointer();
  return 0;
}
