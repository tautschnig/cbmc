// An opaque type, which a.c and b.c complete differently, and an inline
// function taking a pointer to it, as in gnulib's gl_list.h.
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

fn_t addr_a(void);
fn_t addr_b(void);
fn_t table_b(void);
int call_b(list_t l);
int call_via_pointer_b(list_t l);
list_t create_b(void);
