// Preprocessed C input, so that no preprocessor is needed. bool, true,
// nullptr and static_assert are keywords in C23.
bool b = true;
static_assert(sizeof(int) >= 2, "static_assert");

int main(void)
{
  int *p = nullptr;
  return b && p == 0 ? 0 : 1;
}
