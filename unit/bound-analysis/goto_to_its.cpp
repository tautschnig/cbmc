/*******************************************************************\

Module: Unit tests for the translation of GOTO functions into ITSs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for the translation of GOTO functions into integer
/// transition systems

#include <util/exception_utils.h>
#include <util/message.h>

#include <bound-analysis/goto_to_its.h>
#include <bound-analysis/its_export.h>
#include <testing-utils/get_goto_model_from_c.h>
#include <testing-utils/use_catch.h>

#include <regex>
#include <set>
#include <sstream>

/// Translates \p function of the C program \p code.
static itst translate(
  const std::string &code,
  const irep_idt &function,
  goto_to_its_optionst options = {},
  std::size_t inline_limit = 0)
{
  goto_modelt goto_model = get_goto_model_from_c(code);
  goto_model.goto_functions.update();
  null_message_handlert message_handler;
  if(inline_limit > 0)
    its_inline_callees(goto_model, function, inline_limit, 0, message_handler);
  return goto_to_its(goto_model, function, options, message_handler);
}

static std::string print(const itst &its)
{
  std::ostringstream out;
  its.output(out);
  return out.str();
}

static bool contains(const std::string &haystack, const std::string &needle)
{
  return haystack.find(needle) != std::string::npos;
}

/// \return the number of transitions from \p source to \p target
static std::size_t count_transitions(
  const itst &its,
  const irep_idt &source,
  const irep_idt &target)
{
  std::size_t n = 0;
  for(const auto &t : its.transitions())
    if(
      its.location(t.source).name == source &&
      its.location(t.target).name == target)
    {
      ++n;
    }
  return n;
}

static const char *tarjan = R"(
_Bool nondet_bool(void);
void tarjan(unsigned n)
{
  unsigned i = n, j = 0;
  while(i > 0)
  {
    i--;
    j++;
    while(j > 0 && nondet_bool())
      j--;
  }
}
int main() { return 0; }
)";

TEST_CASE("ITS of the tarjan example", "[core][bound-analysis][its]")
{
  const itst its = translate(tarjan, "tarjan");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());

  const auto stats = its.statistics();
  // entry, exit and two loop headers
  REQUIRE(stats.locations == 4);
  REQUIRE(stats.loops == 2);
  REQUIRE(stats.exact_loops == 2);
  REQUIRE(stats.exact_transitions == stats.transitions);

  // the outer loop body, entering the inner loop
  REQUIRE(contains(s, "guard: n >= 0 && i >= 1 && j >= 0 && n#entry >= 0\n"));
  REQUIRE(contains(s, "update: i := i - 1, j := j + 1\n"));
  // the decrement of i is guarded, the increment of j is not
  REQUIRE(contains(s, "assumes j <= 4294967294 (unsigned overflow"));
  REQUIRE(!contains(s, "assumes i >= 1"));
  // entry values
  REQUIRE(contains(s, "update: i := n, j := 0, n#entry := n\n"));
  // the non-deterministic choice of the inner loop is projected away
  REQUIRE(contains(s, "update: j := j - 1\n"));
  REQUIRE(contains(s, "Temporaries:\nLocations:"));
}

TEST_CASE(
  "ITS translation rejects irreducible loops",
  "[core][bound-analysis][its]")
{
  const char *code = R"(
void f(int x)
{
  if(x)
    goto l2;
l1:
  x--;
l2:
  if(x > 0)
    goto l1;
}
int main() { return 0; }
)";
  REQUIRE_THROWS_AS(translate(code, "f"), analysis_exceptiont);
}

TEST_CASE(
  "ITS translation of non-integer values",
  "[core][bound-analysis][its]")
{
  const char *code = R"(
int a[10];
double d;
int ext(void);
void f(int *p, int n)
{
  int i = 0, k = 0, m = n;
  int *q = &k;
  while(i < n && p != 0)
  {
    i = i + *p;
    n = n - a[i % 10];
    if(d > 1.0)
      i++;
    *q = 2;
    if(k > 0)
      i++;
    m = m - ext() - (m & 3) - (m | 1);
    if(m > 0)
      n--;
  }
}
int main() { return 0; }
)";
  SECTION("with memory tracking")
  {
    const itst its = translate(code, "f");
    const std::string s = print(its);
    INFO(s);
    REQUIRE(its.check_well_formed().empty());
    // *p is a variable; the call to ext, which has no body, may modify it
    REQUIRE(contains(s, "\n  *p (f::p) range [-2147483648, 2147483647]\n"));
    REQUIRE(contains(s, ": call (loss), call to ext (no body) may modify *p"));
    // the pointer is an address, so the comparison with NULL is exact
    REQUIRE(!contains(s, "dropped condition: pointer"));
    REQUIRE(contains(s, "guard: p >= 1 && "));
    // q points to k only, so the write through q updates *q and k
    REQUIRE(contains(
      s, "dropped condition: memory write, assignment to *q may modify k"));
    REQUIRE(contains(s, ": array (loss), a[(signed long int)(i % 10)] at"));
    REQUIRE(contains(s, "dropped condition: float, d > 1.0"));
    REQUIRE(its.statistics().exact_loops == 0);
  }

  goto_to_its_optionst options;
  options.track_memory = false;
  const itst its = translate(code, "f", options);
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(contains(s, ": pointer (loss), *p at"));
  REQUIRE(contains(s, ": array (loss), a[(signed long int)(i % 10)] at"));
  REQUIRE(contains(s, "dropped condition: pointer, p != ((signed int *)NULL)"));
  REQUIRE(contains(s, "dropped condition: float, d > 1.0"));
  // the write through q may modify k, whose address is taken; k only
  // occurs in a guard, so this becomes a dropped condition
  REQUIRE(contains(
    s, "dropped condition: memory write, assignment to *q may modify k"));
  REQUIRE(contains(s, ": external, return value of ext"));
  // bit-wise operations with a constant are exact, also for negative m
  REQUIRE(contains(s, ": auxiliary, bits 0 to 1 of m & 3"));
  REQUIRE(contains(s, ": auxiliary, bits 0 to 0 of m | 1"));
  REQUIRE(!contains(s, ": bitwise"));
  const auto stats = its.statistics();
  REQUIRE(stats.loops == 1);
  REQUIRE(stats.exact_loops == 0);
}

TEST_CASE(
  "ITS translation of division and shifts",
  "[core][bound-analysis][its]")
{
  const char *code = R"(
void f(unsigned x, int y)
{
  while(x > 0)
    x = x / 2;
  while(y > 1)
    y = y >> 1;
  while(x > 1000)
    x = (x << 1) + (x & 7) + x % 3;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  const auto stats = its.statistics();
  REQUIRE(stats.loops == 3);
  REQUIRE(stats.exact_loops == 3);
  // x / 2 for x >= 1: x = 2 * q + r, 0 <= r <= 1
  REQUIRE(contains(s, "x - 2*tmp"));
  REQUIRE(contains(s, ": auxiliary, quotient of division by 2"));
  REQUIRE(contains(s, ": auxiliary, bits 0 to 2 of x & (unsigned int)7"));
  REQUIRE(contains(s, ": auxiliary, remainder of division by 3"));
  // the left shift and the sums may exceed the upper limit, but the sums
  // cannot become negative, as the remainders are non-negative
  REQUIRE(contains(s, "assumes 2*x + tmp6 <= 4294967295 (unsigned overflow"));
  REQUIRE(!contains(s, ">= 0 (unsigned overflow"));
  REQUIRE(contains(s, "(unsigned overflow in x << 1 (unsigned 32 bit)"));
}

TEST_CASE(
  "ITS translation computes divisions and masks of constants",
  "[core][bound-analysis][its]")
{
  // constant expressions as in gnulib: MIN(PTRDIFF_MAX, SIZE_MAX / 24) / 2
  // (regcomp.c) and a comparison with SIZE_MAX / 2 (mcel.h); encoded with
  // auxiliary variables, they put constants of 2^63 and more into guards
  const char *code = R"(
unsigned long ext(void);
void f(unsigned long n, long x, long y, const char *p)
{
  long k = -7;
  long b = k / 2 + k % 2 + (k >> 1) + (k & 5) + (k | 2);
  while(x > b)
    x--;
  unsigned long m = (9223372036854775807L < 18446744073709551615UL / 24
                       ? 9223372036854775807L
                       : 18446744073709551615UL / 24) /
                    2;
  while(n < m)
  {
    if(ext() > 18446744073709551615UL / 2)
      break;
    n++;
  }
  // the quotients of p & 7 (zlib crc32_z) and y & 1 (zlib x2nmodp) have
  // bounds such as 2^61 - 1, which follow from the range of p and y
  while(((unsigned long)p & 7) != 0)
    p++;
  while((y & 1) != 0)
    y--;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(its.statistics().exact_loops == 4);
  // -7 / 2 = -3, -7 % 2 = -1, -7 >> 1 = -4, -7 & 5 = 1, -7 | 2 = -5
  REQUIRE(contains(s, "b := -12"));
  // (2^64 - 1) / 24 / 2
  REQUIRE(contains(s, "m := 384307168202282325"));
  REQUIRE(contains(s, "guard: n >= 0 && n - m <= -1 && "));
  REQUIRE(!contains(s, "of division"));
  // the comparison of the return value of ext with 2^63 - 1 is projected
  // away, so the guards contain no constant of 2^63 or more
  std::ostringstream koat;
  output_its_koat(its, koat);
  INFO(koat.str());
  REQUIRE(!std::regex_search(koat.str(), std::regex{"[0-9]{19}"}));
}

TEST_CASE("ITS translation of conditions", "[core][bound-analysis][its]")
{
  const char *code = R"(
void f(int x, int y)
{
  while(x != y)
  {
    if(x < y)
      x++;
    else
      x = x > 0 ? x - 1 : y;
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.statistics().exact_transitions == its.transitions().size());
  // x != y splits into x < y and x > y; with the if and the conditional
  // expression: x < y, x > y && x > 0, x > y && x <= 0
  const auto header = its.locations().back().name;
  REQUIRE(count_transitions(its, header, header) == 3);
  REQUIRE(contains(s, "update: x := y\n"));
}

TEST_CASE("ITS translation ignores do-while(0)", "[core][bound-analysis][its]")
{
  const char *code = R"(
void f(int n)
{
  while(n > 0)
  {
    do
    {
      n--;
    } while(0);
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  INFO(print(its));
  REQUIRE(its.statistics().loops == 1);
  REQUIRE(contains(print(its), "update: n := n - 1\n"));
}

TEST_CASE(
  "ITS translation caps the number of paths",
  "[core][bound-analysis][its]")
{
  const char *code = R"(
_Bool nondet_bool(void);
void f(int n)
{
  int x = 0;
  while(n > 0)
  {
    if(nondet_bool()) x++;
    if(nondet_bool()) x++;
    if(nondet_bool()) x++;
    if(nondet_bool()) x++;
    if(nondet_bool()) x++;
    n--;
  }
}
int main() { return 0; }
)";
  const itst all = translate(code, "f");
  // 2^5 paths through the loop body, with five different updates of x;
  // without slicing they are all kept
  REQUIRE(all.statistics().auxiliary_locations == 0);

  goto_to_its_optionst options;
  options.max_paths = 8;
  options.slice = false;
  const itst capped = translate(code, "f", options);
  const auto stats = capped.statistics();
  INFO(print(capped));
  REQUIRE(stats.auxiliary_locations > 0);
  REQUIRE(stats.loops == 1);
  REQUIRE(stats.exact_loops == 1);
  REQUIRE(capped.check_well_formed().empty());
}

TEST_CASE(
  "ITS translation splits case explosions without join points",
  "[core][bound-analysis][its]")
{
  // each assignment splits the path into three cases (the nondet value is
  // negative, positive or zero), without any branch in the control flow
  const char *code = R"(
int nondet_int(void);
void f(int n)
{
  int x = 0;
  while(n > 0)
  {
    x = x + (nondet_int() != 0);
    x = x + (nondet_int() != 0);
    x = x + (nondet_int() != 0);
    x = x + (nondet_int() != 0);
    x = x + (nondet_int() != 0);
    if(x > 100)
      x = 0;
    n--;
  }
}
int main() { return 0; }
)";
  goto_to_its_optionst options;
  options.max_paths = 16;
  const itst its = translate(code, "f", options);
  INFO(print(its));
  const auto stats = its.statistics();
  REQUIRE(stats.auxiliary_locations >= 5);
  REQUIRE(stats.exact_loops == 1);
  REQUIRE(its.check_well_formed().empty());
}

TEST_CASE(
  "ITS translation inlines loop-free callees",
  "[core][bound-analysis][its]")
{
  const char *code = R"(
int dec(int x) { return x - 1; }
int count(int x) { while(x > 0) x--; return x; }
void f(int n)
{
  while(n > 0)
  {
    n = dec(n);
    count(n);
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f", {}, 64);
  const std::string s = print(its);
  INFO(s);
  REQUIRE(contains(s, "update: n := n - 1\n"));
  // count contains a loop and is not inlined; it has no effect on n
  REQUIRE(its.statistics().exact_loops == 1);

  const itst not_inlined = translate(code, "f");
  REQUIRE(contains(print(not_inlined), ": call (loss), return value of dec"));
}

/// \return the exactness of the loops of \p its: the number of loops
///   without control losses, and whether all loops are exact
static std::size_t control_exact_loops(const itst &its)
{
  return its.statistics().control_exact_loops;
}

static const char *struct_s = R"(
struct S { unsigned i; unsigned n; short c; struct S *next; char *buf; };
)";

TEST_CASE(
  "ITS translation tracks members reached through pointers",
  "[core][bound-analysis][its][its-memory]")
{
  const std::string code = std::string{struct_s} + R"(
void f(struct S *s)
{
  while(s->i < s->n)
    s->i++;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(its.statistics().exact_loops == 1);
  REQUIRE(contains(s, "\n  s->i (f::s) range [0, 4294967295]\n"));
  REQUIRE(contains(s, "\n  s->n#entry (entry value of s->n)"));
  REQUIRE(contains(s, " s->n - s->i >= 1 "));
  REQUIRE(contains(s, "update: s->i := s->i + 1\n"));
  // the validity of s is an assumption, which CBMC can check
  REQUIRE(contains(s, "assumes valid pointer: s is valid (read of s->n)"));
  REQUIRE(its.statistics().exact_loops_with_optimistic_assumptions == 0);
}

TEST_CASE(
  "ITS translation invalidates locations that writes may modify",
  "[core][bound-analysis][its][its-memory]")
{
  // t may point to the same object as s
  const std::string code = std::string{struct_s} + R"(
void f(struct S *s, struct S *t, unsigned *p)
{
  while(s->i < s->n)
  {
    s->i++;
    t->c = 0;
    s->c = 1;
  }
  while(s->i < s->n)
  {
    s->i++;
    *p = 0;
  }
  while(s->i < s->n)
  {
    s->i++;
    t->n = 0;
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  // the first loop writes members of the same object or of a possibly
  // aliasing one, at other offsets or of other types: without assumptions,
  // t->c may still overlap s->n
  REQUIRE(contains(
    s, "control loss: memory write, assignment to t->c may modify s->n"));
  REQUIRE(!contains(s, "assignment to s->c may modify s->n"));
  // p may point to s->n
  REQUIRE(contains(
    s, "control loss: memory write, assignment to *p may modify s->n"));
  REQUIRE(contains(
    s, "control loss: memory write, assignment to t->n may modify s->n"));
  REQUIRE(control_exact_loops(its) == 0);

  SECTION("under the strict-aliasing assumption")
  {
    goto_to_its_optionst options;
    options.assume_strict_aliasing = true;
    const itst strict = translate(code, "f", options);
    const std::string t = print(strict);
    INFO(t);
    REQUIRE(strict.check_well_formed().empty());
    // a short does not overlap an unsigned int, but an unsigned int may
    REQUIRE(contains(
      t, "assumes strict aliasing: assignment to t->c does not modify s->n"));
    REQUIRE(contains(t, "assignment to *p may modify s->n"));
    REQUIRE(control_exact_loops(strict) == 1);
    REQUIRE(
      strict.statistics().control_exact_loops_with_optimistic_assumptions == 1);
  }

  SECTION("under the no-alias assumption")
  {
    goto_to_its_optionst options;
    options.assume_no_alias = true;
    const itst no_alias = translate(code, "f", options);
    const std::string t = print(no_alias);
    INFO(t);
    REQUIRE(no_alias.check_well_formed().empty());
    REQUIRE(
      contains(t, "assumes no alias: assignment to t->n does not modify s->n"));
    REQUIRE(control_exact_loops(no_alias) == 3);
  }
}

TEST_CASE(
  "ITS translation tracks local structures and arrays",
  "[core][bound-analysis][its][its-memory]")
{
  const std::string code = std::string{struct_s} + R"(
void ext(struct S *);
void f(unsigned k, struct S *s)
{
  struct S loc;
  unsigned a[4];
  loc.n = k;
  a[2] = k;
  while(loc.n > 0)
  {
    loc.n--;
    s->n = 0;
    *s->buf = 0;
  }
  while(a[2] > 0)
  {
    a[2]--;
    a[1] = 0;
  }
  while(loc.n < k)
  {
    loc.n++;
    ext(&loc);
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  // loc's address is taken, but it is passed to ext only in the last loop
  // (a flow-insensitive analysis lets it escape everywhere, though): the
  // writes through pointers from s may modify it
  REQUIRE(contains(s, "\n  loc.n (f::1::loc) range [0, 4294967295]\n"));
  REQUIRE(contains(s, "\n  a[2l] (f::1::a) range [0, 4294967295]\n"));
  // a[1] is another element; the array's address is never taken
  REQUIRE(!contains(s, "may modify a[2l]"));
  REQUIRE(contains(s, "call to ext (no body) may modify loc.n"));
  REQUIRE(control_exact_loops(its) == 1);
}

TEST_CASE(
  "ITS translation uses write summaries of callees",
  "[core][bound-analysis][its][its-memory]")
{
  const std::string code = std::string{struct_s} + R"(
#include <string.h>
void touch(struct S *p) { p->c = 0; }
void reset(struct S *p) { p->n = 0; }
void f(struct S *s, const char *str)
{
  unsigned len = 0;
  while(s->i < s->n)
  {
    s->i++;
    touch(s);
    len += strlen(str);
  }
  while(s->i < s->n)
  {
    s->i++;
    reset(s);
  }
}
int main() { return 0; }
)";
  // no inlining
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(!contains(s, "call to touch may modify s->n"));
  REQUIRE(!contains(s, "call to strlen may modify"));
  REQUIRE(contains(s, "control loss: call, call to reset may modify s->n"));
  REQUIRE(control_exact_loops(its) == 1);
}

TEST_CASE(
  "ITS translation treats pointers as addresses",
  "[core][bound-analysis][its][its-memory]")
{
  const std::string code = std::string{struct_s} + R"(
long f(char *p, char *end, int *q, struct S *l)
{
  int a[10];
  int *r = a;
  while(p < end)
    p++;
  while(r < &a[10])
    r++;
  long d = (end - p) + (r - q);
  while(l != 0)
    l = l->next;
  return d;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(contains(s, "guard: p >= 0 && p - end <= -1"));
  REQUIRE(contains(s, "update: p := p + 1\n"));
  // elements of int are 4 bytes; &a is a ghost variable
  REQUIRE(contains(s, "update: r := r + 4\n"));
  REQUIRE(contains(s, "r - &a <= 39"));
  REQUIRE(
    contains(s, "assumes valid pointer: p and end point into the same object"));
  // walking a list loses the next pointer of the new element
  REQUIRE(contains(s, "control loss: pointer, l->next after a change of l"));
  REQUIRE(control_exact_loops(its) == 2);
}

TEST_CASE(
  "ITS translation does not let errno writes invalidate locations",
  "[core][bound-analysis][its][its-memory]")
{
  const std::string code = std::string{struct_s} + R"(
#include <errno.h>
#include <stdlib.h>
void f(struct S *s, const char *str)
{
  while(s->i < s->n)
  {
    s->i++;
    errno = 0;
    long v = strtol(str, 0, 10);
    if(errno != 0)
      break;
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  // all accesses to errno are one variable; strtol sets it, which is an
  // output of the library, not a loss
  REQUIRE(!contains(s, "may modify s->n"));
  REQUIRE(!contains(s, "dropped condition"));
  REQUIRE(its.statistics().exact_loops == 1);

  goto_to_its_optionst options;
  options.slice = false;
  const std::string unsliced = print(translate(code, "f", options));
  INFO(unsliced);
  REQUIRE(
    contains(unsliced, "\n  errno (errno) range [-2147483648, 2147483647]\n"));
  REQUIRE(contains(unsliced, ": external, call to strtol may modify errno"));
}

TEST_CASE(
  "ITS translation checks conversions to enumerations",
  "[core][bound-analysis][its]")
{
  // the enumeration has no negative constants, so its representation is
  // unsigned: converting a negative int wraps around
  const char *code = R"(
enum E { A, B, C };
void f(int x)
{
  enum E e = (enum E)x;
  while(e != A)
    e = (enum E)(e - 1);
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(contains(s, "\n  e (f::1::e) range [0, 4294967295]\n"));
  REQUIRE(contains(s, "assumes x >= 0 (conversion in (enum E)x (unsigned 32"));
  REQUIRE(its.statistics().exact_loops == 1);
}

TEST_CASE(
  "ITS translation tracks bit-fields",
  "[core][bound-analysis][its][its-memory]")
{
  const char *code = R"(
struct T { unsigned bf : 3; };
void f(struct T *t, unsigned x)
{
  t->bf = x;
  while(t->bf > 0)
    t->bf--;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(contains(s, "\n  t->bf (f::t) range [0, 7]\n"));
  // the assignment truncates to 3 bits
  REQUIRE(contains(s, "assumes x <= 7 (conversion in "));
  REQUIRE(its.statistics().exact_loops == 1);
}

TEST_CASE(
  "ITS translation: character types alias everything under strict aliasing",
  "[core][bound-analysis][its][its-memory]")
{
  const char *code = R"(
struct S { unsigned i; unsigned n; char tag[4]; };
void f(struct S *s, unsigned *q, long *l)
{
  while(s->i < s->n)
  {
    s->i++;
    *(char *)q = 0;
  }
  while(s->tag[1] != 0)
  {
    s->tag[1] = 0;
    *l = 0;
  }
  while(s->i < s->n)
  {
    s->i++;
    *l = 0;
  }
}
int main() { return 0; }
)";
  goto_to_its_optionst options;
  options.assume_strict_aliasing = true;
  const itst its = translate(code, "f", options);
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  // a write of a character type may modify any location
  REQUIRE(contains(s, "assignment to *((char *)q) may modify s->n"));
  // a location of a character type may be part of an object of any type
  REQUIRE(contains(s, "assignment to *l may modify s->tag[1l]"));
  // a long does not overlap an unsigned int
  REQUIRE(contains(
    s, "assumes strict aliasing: assignment to *l does not modify s->n"));
  REQUIRE(
    its.statistics().control_exact_loops_with_optimistic_assumptions == 1);
}

TEST_CASE(
  "ITS translation assumes that writes stay within their objects",
  "[core][bound-analysis][its]")
{
  // the alias analysis decides that the writes leave i and n unchanged,
  // which relies on each write staying within its object; the assumption
  // must survive slicing although the written locations are not tracked
  const char *code = R"(
struct s
{
  int a[4];
};
void f(int *dst, int n)
{
  struct s local;
  int buffer[8];
  for(int i = 0; i < n; i++)
  {
    dst[i] = 0;
    buffer[i] = 0;
    local.a[2] = 0;
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  INFO(print(its));
  REQUIRE(its.check_well_formed().empty());
  std::set<std::string> writes;
  for(const auto &t : its.transitions())
  {
    for(const auto &a : t.assumptions)
    {
      if(a.all_variables)
      {
        REQUIRE(a.kind == its_assumptiont::kindt::VALID_POINTER);
        writes.insert(a.description);
      }
    }
  }
  // dst[i] and buffer[i] may be out of bounds; local.a[2] is not
  REQUIRE(writes.size() == 2);
  for(const auto &w : writes)
    REQUIRE(w.find("a[") == std::string::npos);
}

TEST_CASE(
  "ITS translation does not compute values that reach no condition",
  "[core][bound-analysis][its]")
{
  // the value stored in *p is never tested, so its case split must not
  // split the loop's transition
  const char *code = R"(
void f(unsigned *p, unsigned n, unsigned w)
{
  while(n > 0)
  {
    unsigned m = *p;
    *p = m >= w ? m - w : 0;
    n--;
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(its.statistics().transitions == 3);
  REQUIRE(its.statistics().exact_loops == 1);
  REQUIRE_FALSE(its.find_variable("*p").has_value());
  // the write is still assumed to stay within its object, as the counter
  // n is unchanged only if it does
  REQUIRE(contains(s, "assumes valid pointer: the write of *p stays within"));

  // without slicing, all values are computed
  goto_to_its_optionst options;
  options.slice = false;
  const itst unsliced = translate(code, "f", options);
  INFO(print(unsliced));
  REQUIRE(unsliced.statistics().transitions == 4);
}

TEST_CASE(
  "ITS translation of bit-wise operations with constants",
  "[core][bound-analysis][its]")
{
  const char *code = R"(
void f(unsigned x, int y, unsigned char c)
{
  while((x & 16u) != 0)
    x = x - 16u;
  while(y > 0)
    y = (y ^ 5) - 6;
  while((c & ~0x7F) != 0)
    c = c - 1;
  while(x != 0)
    x = ~x;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  const auto stats = its.statistics();
  REQUIRE(stats.loops == 4);
  REQUIRE(stats.exact_loops == 4);
  // x & 16: x = 32 q + 16 b + r with b in [0, 1] and r in [0, 15]
  REQUIRE(contains(s, ": auxiliary, bits 4 to 4 of x & 16u"));
  REQUIRE(contains(s, ": auxiliary, bits 0 to 3 of x & 16u"));
  // c & ~0x7F is c - (c & 0x7F)
  REQUIRE(contains(s, ": auxiliary, bits 0 to 6 of (signed int)c & ~0x7F"));
  // the bounds of the quotient follow from those of x, they are not part of
  // the guard
  REQUIRE(contains(s, "x - 32*tmp1 - tmp2 - 16*tmp3 = 0"));
  REQUIRE(!contains(s, "tmp1 >= 0"));
  REQUIRE(!contains(s, "134217727"));
  // ~x for unsigned x is 4294967295 - x
  REQUIRE(contains(s, "update: x := -x + 4294967295\n"));
  REQUIRE(!contains(s, ": bitwise"));
}

TEST_CASE(
  "ITS slicing removes definitions of auxiliary variables",
  "[core][bound-analysis][its]")
{
  // the first loop computes x from an unknown value, but its own control
  // does not depend on x: the definition p[i] = 2 * q + r does not make
  // p[i] relevant for the first loop
  const char *code = R"(
void f(unsigned n, unsigned *p, unsigned i)
{
  unsigned x = 0;
  while(n > 0)
  {
    x = p[i] / 2;
    n--;
  }
  while(x > 0)
    x--;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  const auto stats = its.statistics();
  REQUIRE(stats.loops == 2);
  REQUIRE(stats.exact_loops == 1);
  REQUIRE(stats.control_exact_loops == 2);
}

TEST_CASE(
  "ITS translation of scans to a terminating zero",
  "[core][bound-analysis][its][its-memory]")
{
  const char *code = R"(
unsigned long len(const char *s)
{
  const char *p = s;
  while(*p != 0)
    p++;
  return p - s;
}
void post(const char *str)
{
  unsigned n = 0;
  do
    n++;
  while(*str++);
}
void args(char **argv)
{
  while(*argv)
    argv++;
}
void two(const char *p)
{
  while(*p)
    p += 2;
}
const char *skip(const char *p)
{
  while(*p == ' ')
    p++;
  return p;
}
int main() { return 0; }
)";
  {
    const itst its = translate(code, "len");
    const std::string s = print(its);
    INFO(s);
    REQUIRE(its.check_well_formed().empty());
    REQUIRE(its.statistics().exact_loops == 1);
    // the terminator of p is the one of s, an input
    REQUIRE(contains(s, "\n  term(s)#entry (entry value of term(s))"));
    REQUIRE(contains(s, "term(p) := term(s)"));
    REQUIRE(contains(s, "p - term(p) <= -1"));
    REQUIRE(contains(s, "update: p := p + 1\n"));
    REQUIRE(contains(s, "assumes valid pointer: p is valid (zero test of *p)"));
  }
  {
    const itst its = translate(code, "post");
    INFO(print(its));
    REQUIRE(its.check_well_formed().empty());
    REQUIRE(its.statistics().exact_loops == 1);
  }
  {
    // elements of pointer type, terminated by a null pointer
    const itst its = translate(code, "args");
    const std::string s = print(its);
    INFO(s);
    REQUIRE(its.statistics().exact_loops == 1);
    REQUIRE(contains(s, "update: argv := argv + 8\n"));
  }
  {
    // a step of 2 may jump over the terminator: then the next terminator
    // is unknown
    const itst its = translate(code, "two");
    const std::string s = print(its);
    INFO(s);
    REQUIRE(contains(s, "control loss: pointer, terminator of p after an"));
  }
  {
    // the characters are unknown, but *p == ' ' implies *p != 0, so the
    // loop runs at most until the terminator
    const itst its = translate(code, "skip");
    const std::string s = print(its);
    INFO(s);
    REQUIRE(its.check_well_formed().empty());
    REQUIRE(contains(s, "p - term(p) <= -1"));
    REQUIRE(contains(s, "control loss: pointer, *p after a change of p"));
  }
}

TEST_CASE(
  "ITS translation invalidates terminators that writes may modify",
  "[core][bound-analysis][its][its-memory]")
{
  const char *code = R"(
void f(char *p, char *t)
{
  while(*p)
  {
    p++;
    *t = 'x';
  }
  while(*p)
  {
    *p = 0;
    p++;
  }
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  // t may point into p's object, behind p
  REQUIRE(contains(
    s, "control loss: memory write, assignment to *t may modify term(p)"));
  // writing a zero at p makes p its own terminator, so the terminator after
  // p is not known any more
  REQUIRE(contains(s, "control loss: pointer, terminator of p after an"));
  REQUIRE(its.statistics().control_exact_loops == 0);
}

TEST_CASE(
  "ITS translation treats library outputs as inputs",
  "[core][bound-analysis][its][its-memory]")
{
  const char *code = R"(
#include <getopt.h>
#include <stddef.h>
int f(int argc, char **argv)
{
  int c;
  int n = 0;
  while((c = getopt_long(argc, argv, "a:", NULL, NULL)) != -1)
  {
    if(optarg != NULL)
      n++;
  }
  return n + optind;
}
int main() { return 0; }
)";
  const itst its = translate(code, "f");
  const std::string s = print(its);
  INFO(s);
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(its.statistics().exact_loops == 1);
  REQUIRE(!contains(s, "loss"));

  goto_to_its_optionst options;
  options.slice = false;
  const std::string unsliced = print(translate(code, "f", options));
  INFO(unsliced);
  REQUIRE(
    contains(unsliced, ": external, call to getopt_long may modify optarg"));
}
