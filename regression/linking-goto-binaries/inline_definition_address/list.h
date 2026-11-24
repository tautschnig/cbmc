// An opaque type, which main.c and other.c complete differently, and an
// inline function taking a pointer to it, as in gnulib's gl_list.h.
typedef struct impl *list_t;

struct impl_base
{
  int tag;
};

inline int list_tag(list_t l)
{
  return ((struct impl_base *)l)->tag;
}

typedef int (*fn_t)(list_t);

fn_t addr_other(void);
fn_t table_other(void);
int call_other(list_t l);
int call_via_pointer_other(list_t l);
list_t create_other(void);
