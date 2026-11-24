// Machine modes that GCC accepts, with and without surrounding double
// underscores, on objects, typedefs, members and parameters.
#define CONCAT(a, b) a##b
#define CONCAT2(a, b) CONCAT(a, b)

#define STATIC_ASSERT(condition)                                               \
  int CONCAT2(some_array, __LINE__)[(condition) ? 1 : -1]

#ifdef __GNUC__

#  define MODE(name, base, M, size)                                            \
    typedef base name##_t __attribute__((mode(M)));                            \
    STATIC_ASSERT(sizeof(name##_t) == (size));                                 \
    typedef base name##_u __attribute__((__mode__(__##M##__)));                \
    STATIC_ASSERT(sizeof(name##_u) == (size));                                 \
    base name##_object __attribute__((mode(M)));                               \
    STATIC_ASSERT(sizeof(name##_object) == (size));                            \
    struct name##_struct                                                       \
    {                                                                          \
      char c;                                                                  \
      base member __attribute__((mode(M)));                                    \
    };                                                                         \
    STATIC_ASSERT(sizeof(((struct name##_struct *)0)->member) == (size));      \
    int name##_function(base parameter __attribute__((mode(M))))               \
    {                                                                          \
      return sizeof(parameter);                                                \
    }

// integer modes
MODE(qi, int, QI, 1)
MODE(hi, int, HI, 2)
MODE(si, int, SI, 4)
MODE(di, int, DI, 8)
MODE(ti, int, TI, 16)
MODE(byte, int, byte, 1)
MODE(word, int, word, sizeof(void *))
MODE(pointer, int, pointer, sizeof(void *))
// unwind.h: typedef unsigned _Unwind_Word __attribute__((__mode__(__unwind_word__)));
MODE(unwind_word, unsigned, unwind_word, sizeof(void *))

// floating-point modes
MODE(hf, float, HF, 2)
MODE(sf, double, SF, 4)
MODE(df, float, DF, 8)
MODE(tf, float, TF, 16)
#  if defined(__i386__) || defined(__x86_64__)
MODE(xf, float, XF, sizeof(long double))
#  endif
#  if defined(__aarch64__)
// TF is long double on AArch64, and __float128 on x86
STATIC_ASSERT(__builtin_types_compatible_p(tf_t, long double));
#  endif

// complex modes, with floating-point or integer components
MODE(hc, _Complex float, HC, 4)
MODE(sc, _Complex double, SC, 8)
MODE(dc, _Complex float, DC, 16)
MODE(tc, _Complex float, TC, 32)
MODE(cqi, _Complex int, CQI, 2)
MODE(chi, _Complex float, CHI, 4)
MODE(csi, _Complex int, CSI, 8)
MODE(cdi, _Complex int, CDI, 16)
MODE(cti, _Complex int, CTI, 32)
STATIC_ASSERT(sizeof(__real__(*(cqi_t *)0)) == 1);

// vector modes (deprecated in GCC)
MODE(v4si, int, V4SI, 16)
MODE(v8qi, unsigned, V8QI, 8)
MODE(v2di, long, V2DI, 16)
MODE(v4hf, float, V4HF, 8)
MODE(v4sf, float, V4SF, 16)
MODE(v2df, double, V2DF, 16)

// the mode keeps the signedness
typedef unsigned uqi_t __attribute__((mode(QI)));
STATIC_ASSERT((uqi_t)-1 == 255);
typedef signed char sdi_t __attribute__((mode(DI)));
STATIC_ASSERT((sdi_t)-1 < 0);
typedef _Complex unsigned cuqi_t __attribute__((mode(CQI)));
typedef unsigned v4usi_t __attribute__((mode(V4SI)));

// pointer modes
int *__attribute__((mode(pointer))) pointer1;
typedef int *int_pointer_t __attribute__((__mode__(__pointer__)));
int *pointer2 __attribute__((mode(pointer)));
STATIC_ASSERT(sizeof(pointer1) == sizeof(void *));

// qualifiers and other attributes are kept
const int __attribute__((mode(DI))) const_object = 1;
int aligned_object __attribute__((mode(DI), aligned(32)));
STATIC_ASSERT(sizeof(aligned_object) == 8);
STATIC_ASSERT(__alignof__(aligned_object) == 32);

#endif

int main(void)
{
#ifdef __GNUC__
  di_t big = 1;
  big <<= 40;
  __CPROVER_assert(big != 0, "DI has 64 bits");
  df_t d = 16777217;
  __CPROVER_assert(d - 16777216 == 1, "DF is double precision");
  v4usi_t v = {1, 2, 3, 0xffffffffu};
  __CPROVER_assert(v[3] > 0, "the elements are unsigned");
  __CPROVER_assert(di_function(0) == 8, "parameter");
  cuqi_t c = 255;
  __CPROVER_assert(__real__ c > 0, "the components are unsigned");
#endif
  return 0;
}
