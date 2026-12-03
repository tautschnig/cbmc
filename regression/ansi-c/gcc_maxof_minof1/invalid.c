int a;

#ifdef FLOAT
int x = _Maxof(float);
#endif

#ifdef POINTER
int x = _Minof(int *);
#endif

#ifdef STRUCT
struct s
{
  int i;
};
int x = _Maxof(struct s);
#endif

#ifdef EXPRESSION
int x = _Maxof(a);
#endif

int main(void)
{
  return 0;
}
