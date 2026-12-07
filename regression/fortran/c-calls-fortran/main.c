/* calls Fortran procedures as gfortran names them */
int twice_(int *);
void scale_(float *, int *);

int main(void)
{
  int k = 21;
  __CPROVER_assert(twice_(&k) == 42, "function result");
  float v[3] = {1.0f, 2.0f, 3.0f};
  int n = 3;
  scale_(v, &n);
  __CPROVER_assert(v[2] == 6.0f, "array argument");
  return 0;
}
