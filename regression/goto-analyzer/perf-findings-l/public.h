// an installed header of the library: its structs are public ABI
struct public_record
{
  char kind;
  long id;
  char flag;
  long offset;
  char mark;
  long length;
  struct public_record *next;
};
