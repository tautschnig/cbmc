struct larger
{
  long a;
  long b;
};

// larger than the definition of object
extern struct larger object;

int main(void)
{
  return object.b == 0;
}
