// The GNU assembler's .weak makes foo weak, as the attribute does in
// function.c (several statements, a list of names, before the definition).
__asm__(".globl foo; .weak foo, baz");

void foo(void)
{
}

// only declared
void bar(void);

void *foo_function_address(void)
{
  return (void *)foo;
}

void *bar_function_address(void)
{
  return (void *)&bar;
}

void call_foo(void)
{
  foo();
}
