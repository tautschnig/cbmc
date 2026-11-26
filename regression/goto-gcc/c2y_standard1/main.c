// C23 keywords, which C2y retains: these are identifiers before C23
bool b = true;
static_assert(alignof(int) == _Alignof(int), "alignof");
_Static_assert(_Generic(false, bool: 1, default: 0), "bool");
thread_local int t;

int main(void)
{
  int *p = nullptr;
  return b && p == 0 ? 0 : 1;
}
