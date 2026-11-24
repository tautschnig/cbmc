// before C23, constexpr is an ordinary identifier
int constexpr = 1;

int main(void)
{
  return constexpr - 1;
}
