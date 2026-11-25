int memory[5];
int top;
int nondet_int(void);

void alloc(int *idx)
{
  *idx = nondet_int();
  __CPROVER_assume(*idx > 0 && *idx < 4);
}

void push(void)
{
  int newTop;
  alloc(&newTop);
  while(1)
  {
    memory[newTop + 1] = top;
    if(top)
      return;
  }
}

int main(void)
{
  while(1)
    push();
}
