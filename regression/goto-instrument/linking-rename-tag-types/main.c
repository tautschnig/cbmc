// The enums are only forward-declared here (GNU C), and the structs have
// different bodies than in module.c, but again the same body as each other:
// linking renames them, and the renamed types must remain different types.
enum E1;
enum E2;
void f1(enum E1 *p)
{
  (void)p;
}
void f2(enum E2 *p)
{
  (void)p;
}

struct A
{
  int y;
};
struct B
{
  int y;
};
struct A a2[2];
struct B b2[3];

int main(void)
{
  return a2[1].y + b2[2].y;
}
