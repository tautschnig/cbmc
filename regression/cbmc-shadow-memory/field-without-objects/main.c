// A declared global field, but no global or dynamic object that shadow
// memory covers: the field of a local variable has the initial value, and
// setting it changes nothing (as when a global variable exists).
int main()
{
  __CPROVER_field_decl_global("f", (char)0);
  int x;
  char before = __CPROVER_get_field(&x, "f");
  __CPROVER_assert(before == 0, "get before any shadowed object");
  __CPROVER_set_field(&x, "f", 1);
  char after = __CPROVER_get_field(&x, "f");
  __CPROVER_assert(after == 0, "set of an object without shadow memory");
  return 0;
}
