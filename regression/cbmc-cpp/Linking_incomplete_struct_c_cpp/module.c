struct S;

struct S *c_object;

int c_is_null(void)
{
  return c_object == 0;
}
