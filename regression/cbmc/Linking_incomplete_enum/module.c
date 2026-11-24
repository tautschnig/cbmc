// enum E is only forward-declared here (GNU C), and completed in main.c
enum E;
extern enum E x;

enum E *addr(void)
{
  return &x;
}

int is_set(const enum E *p);
