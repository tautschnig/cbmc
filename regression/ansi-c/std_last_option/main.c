// As with gcc, the last -std option takes effect: C99, in which bool is not a
// keyword.
int main(void)
{
  int bool = 0;
  return bool;
}
