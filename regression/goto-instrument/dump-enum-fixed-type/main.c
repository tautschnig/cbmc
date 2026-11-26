#include <assert.h>
#include <stdint.h>

enum level : uint8_t
{
  LOW,
  HIGH
};

enum sign : int8_t
{
  NEG = -1
};

// declared only, which makes it a complete type (C23 6.7.2.2)
enum wide : int64_t;

struct pair
{
  enum level a, b;
};

struct pair p = {LOW, HIGH};
enum sign signs[2];
enum wide wides[2];

int main(void)
{
  // dump-c prints sizeof as constants; pointer differences test the layout of
  // the dumped program
  assert((char *)&p.b - (char *)&p.a == 1);
  assert(p.b == HIGH);
  assert((char *)&signs[1] - (char *)&signs[0] == 1);
  signs[0] = NEG;
  assert(signs[0] < 0);
  assert((char *)&wides[1] - (char *)&wides[0] == 8);
  return 0;
}
