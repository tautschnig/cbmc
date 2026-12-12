#include <stdbool.h>

// Values of an enumeration and of a complex type converted to truth values,
// (_Bool)x, in loops: the conversion is x != 0, with a 0 of x's type, which
// for an enumeration is its tag type.
enum state
{
  IDLE,
  BUSY
};

// a bool function that returns an enumeration, as systemd's
// dev_console_colors_enabled does; it is inlined into the loop
bool is_busy(enum state s)
{
  return s;
}

void returned(int n, enum state s)
{
  for(int i = 0; i < n; i++)
  {
    if(is_busy(s))
      n--;
  }
}

void assigned(int n, enum state s)
{
  for(int i = 0; i < n; i++)
  {
    bool b = s;
    if(b)
      n--;
  }
}

void in_guard(int n, enum state s)
{
  for(int i = 0; i < n && (bool)s; i++)
    ;
}

void complex_value(int n, _Complex double z)
{
  for(int i = 0; i < n; i++)
  {
    bool b = z;
    if(b)
      n--;
  }
}

int main()
{
  return 0;
}
