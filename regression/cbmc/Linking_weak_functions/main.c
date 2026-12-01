#include <assert.h>

// link1.c, link2.c and link3.c declare or define each of these functions as
// the function names say.
int weak_strong(void);
int weak_strong_weak(void);
int strong_weak(void);
int weak_weak(void);
int weak_weak_other_type(int);
int call_weak_declaration(void);
int call_declaration_weak(void);
int weak_alias_strong(void);

int main(void)
{
  assert(weak_strong() == 2);
  assert(weak_strong_weak() == 2);
  assert(strong_weak() == 1);
  assert(weak_weak() == 1);
  assert(weak_weak_other_type(1) == 1);
  assert(call_weak_declaration() == 1);
  assert(call_declaration_weak() == 2);
  assert(weak_alias_strong() == 2);
  return 0;
}
