#include <assert.h>

int nondet_int(void);

int main(void)
{
  int x = 0;
  while(1)
  {
    if(nondet_int())
    {
      if(x < 10)
        x++;
    }
    else
    {
      // never left (as in thr1 of SV-COMP's
      // pthread-ext/41_FreeBSD_abd_kbd_sliced)
      while(1)
      {
        assert(x <= 10);
        if(x > 0)
          x--;
      }
    }
  }
}
