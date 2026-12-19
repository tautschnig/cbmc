// vtk9's vendored CGNS (ThirdParty/cgns/vtkcgns/src/cgns_internals.c):
// the mid-level reader, which VTK's own readers do not call
struct cgns_cperio
{
  char name[33];
  void *link;
  int narrays;
  void *array;
  int data_class;
  void *units;
  int nuser_data;
  void *user_data;
};

struct cgns_cperio *vtkcgns_cgi_read_integral(int n)
{
  struct cgns_cperio *p = malloc(n * sizeof(struct cgns_cperio));
  p->narrays = n;
  return p;
}

// a vendored function that the program calls
struct cgns_link
{
  int kind;
  void *target;
  int depth;
  void *next;
};

struct cgns_link *vtkcgns_link_new(void)
{
  struct cgns_link *l = malloc(sizeof(struct cgns_link));
  l->kind = 1;
  return l;
}
