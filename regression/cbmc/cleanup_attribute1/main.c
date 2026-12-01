#include <assert.h>
#include <stdlib.h>

// Records the values of the variables that are cleaned up, in order.
static int trace[16];
static int trace_length;

static void record(int *p)
{
  trace[trace_length++] = *p;
}

static void reset(void)
{
  trace_length = 0;
}

static int return_from_nested_scope(int n)
{
  __attribute__((cleanup(record))) int a = 1;
  {
    __attribute__((cleanup(record))) int b = 2;
    __attribute__((cleanup(record))) int c = 3;
    if(n)
      return b + 10;
  }
  return 0;
}

static void set_to_99(int *p)
{
  record(p);
  *p = 99;
}

static int return_value_before_cleanup(void)
{
  __attribute__((cleanup(set_to_99))) int x = 5;
  return x;
}

static void loops(void)
{
  for(int i = 0; i < 3; i++)
  {
    __attribute__((cleanup(record))) int v = 100 + i;
    if(i == 0)
      continue;
    if(i == 1)
      break;
  }

  int j = 0;
  while(j < 2)
  {
    __attribute__((cleanup(record))) int w = 200 + j;
    j++;
  }

  do
  {
    __attribute__((cleanup(record))) int w = 300;
    if(j)
      break;
  } while(0);
}

static void gotos(void)
{
  {
    __attribute__((cleanup(record))) int g = 400;
    goto out;
  }
out:;
  // jumping backwards over a declaration leaves the scope of the variable
  int n = 0;
  {
  again:;
    __attribute__((cleanup(record))) int h = 500 + n;
    if(n++ < 2)
      goto again;
  }
  // a jump within the scope of the variable does not leave it
  {
    __attribute__((cleanup(record))) int k = 600;
    goto inside;
  inside:;
  }
}

static void switch_break(int x)
{
  switch(x)
  {
  case 0:
  {
    __attribute__((cleanup(record))) int s = 700;
    break;
  }
  case 1:
    break;
  }
}

static void for_init(void)
{
  // runs once, when the loop is left
  for(__attribute__((cleanup(record))) int i = 800; i < 802; i++)
    ;
  for(__attribute__((cleanup(record))) int i = 810;; i++)
  {
    if(i == 811)
      break;
  }
  // applies to the declarator that follows the attribute only
  for(int i = 820, __attribute__((cleanup(record))) j = 821; i < 821; i++)
    ;
}

static void declaration_lists(void)
{
  // applies to all declarators
  {
    __attribute__((cleanup(record))) int a = 1, b = 2, c = 3;
  }
  // applies to the declarator it follows only
  {
    int a __attribute__((cleanup(record))) = 4, b = 5, c = 6;
  }
  {
    int __attribute__((cleanup(record))) a = 7, b = 8;
  }
}

static void record_negated(int *p)
{
  trace[trace_length++] = -*p;
}

static void precedence(void)
{
  // an attribute among the declaration specifiers takes precedence over one
  // following the declarator, as with GCC and Clang
  {
    __attribute__((cleanup(record))) int a
      __attribute__((cleanup(record_negated))) = 1;
  }
  {
    __attribute__((cleanup(record))) int a = 2, b __attribute__((
                                                  cleanup(record_negated))) = 3;
  }
}

static int statement_expression(int n)
{
  int r;
  r = ({
    __attribute__((cleanup(set_to_99))) int x = 7;
    if(n)
      goto out;
    x;
  });
  return r;
out:
  return -1;
}

static int ignored_return_value(int *p)
{
  record(p);
  return 42;
}

static void untyped(void *p)
{
  record((int *)p);
}

static void return_value_and_void_pointer(void)
{
  __attribute__((cleanup(ignored_return_value))) int x = 1000;
  __attribute__((cleanup(untyped))) int y = 1001;
}

static void record_vla(int (*p)[])
{
  record(&(*p)[1]);
}

static void vla(int n)
{
  int a[n] __attribute__((cleanup(record_vla)));
  a[1] = 1100;
  __attribute__((cleanup(record))) int after = 1101;
}

#ifndef __clang__
// GCC accepts jumps into the scope of a variable with a cleanup attribute
// (Clang rejects them), and runs the cleanup when the scope is left.
static void goto_into_scope(void)
{
  goto in;
  {
    __attribute__((cleanup(record))) int x = 1200;
  in:;
  }
}
#endif

static void must_not_run(int *p)
{
  assert(0);
}

static void exit_without_cleanup(void)
{
  __attribute__((cleanup(must_not_run))) int x = 1300;
  exit(0);
}

int main(void)
{
  reset();
  assert(return_from_nested_scope(1) == 12);
  assert(trace_length == 3);
  assert(trace[0] == 3 && trace[1] == 2 && trace[2] == 1);

  reset();
  assert(return_from_nested_scope(0) == 0);
  assert(trace_length == 3);
  assert(trace[0] == 3 && trace[1] == 2 && trace[2] == 1);

  reset();
  assert(return_value_before_cleanup() == 5);
  assert(trace_length == 1 && trace[0] == 5);

  reset();
  loops();
  assert(trace_length == 5);
  assert(trace[0] == 100 && trace[1] == 101);
  assert(trace[2] == 200 && trace[3] == 201);
  assert(trace[4] == 300);

  reset();
  gotos();
  assert(trace_length == 5);
  assert(trace[0] == 400);
  assert(trace[1] == 500 && trace[2] == 501 && trace[3] == 502);
  assert(trace[4] == 600);

  reset();
  switch_break(0);
  switch_break(1);
  assert(trace_length == 1 && trace[0] == 700);

  reset();
  for_init();
  assert(trace_length == 3);
  assert(trace[0] == 802 && trace[1] == 811 && trace[2] == 821);

  reset();
  declaration_lists();
  assert(trace_length == 6);
  assert(trace[0] == 3 && trace[1] == 2 && trace[2] == 1);
  assert(trace[3] == 4 && trace[4] == 8 && trace[5] == 7);

  reset();
  precedence();
  assert(trace_length == 3);
  assert(trace[0] == 1 && trace[1] == 3 && trace[2] == 2);

  reset();
  assert(statement_expression(0) == 7);
  assert(statement_expression(1) == -1);
  assert(trace_length == 2 && trace[0] == 7 && trace[1] == 7);

  reset();
  return_value_and_void_pointer();
  assert(trace_length == 2 && trace[0] == 1001 && trace[1] == 1000);

  reset();
  vla(3);
  assert(trace_length == 2 && trace[0] == 1101 && trace[1] == 1100);

#ifndef __clang__
  reset();
  goto_into_scope();
  assert(trace_length == 1);
#endif

  // exit does not leave the scope of x
  exit_without_cleanup();
  return 1;
}
