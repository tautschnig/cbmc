typedef enum State
{
  STATE_A,
  STATE_B
} State;

int main(void)
{
  State s = STATE_B;
  // C11 6.5.1.1p2: State is compatible with unsigned int (C11 6.7.2.2p4, as
  // GCC and Clang choose it), so these associations violate a constraint.
  return _Generic(s, State: 1, unsigned: 2);
}
