#include <assert.h>

// Declared without a prototype: calls pass their promoted arguments, whose
// types differ from the parameters' in the definitions below.
void message();
void select_mode();
void scale();

enum mode
{
  RAW,
  COOKED
};

int last;
enum mode current;
float scaled;

int main()
{
  char line[10];
  // a pointer for an int parameter (undefined behaviour), converted
  message("%s", line);
  // an int for an enumeration parameter, converted
  select_mode(1);
  assert(current == COOKED);
  // a double for a float parameter of an old-style definition, converted
  scale(2.5f);
  assert(scaled == 2.5f);
  // a double for an int parameter (undefined behaviour): a
  // non-deterministic value
  message("%f", 1.5);
  assert(last == 1);
  return 0;
}

void message(fmt, a) char *fmt;
int a;
{
  last = a;
}

void select_mode(m) enum mode m;
{
  current = m;
}

void scale(f) float f;
{
  scaled = f;
}
