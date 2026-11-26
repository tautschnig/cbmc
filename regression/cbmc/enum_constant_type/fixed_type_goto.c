#include <stdint.h>

enum level : uint8_t
{
  LOW,
  HIGH
};

int main(void)
{
  enum level l = HIGH;
  return l == HIGH;
}
