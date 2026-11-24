// Preprocessed input, so that --c2y works with preprocessors that do not
// know C2y. C2y retains the keywords of C23, which are identifiers before.
bool b = true;
static_assert(alignof(int) == _Alignof(int), "alignof");

int main(void)
{
  int *p = nullptr;
  __CPROVER_assert(b, "bool and true are keywords");
  __CPROVER_assert(p == 0, "nullptr is a keyword");
  return 0;
}
