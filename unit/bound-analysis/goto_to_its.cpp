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
#include <testing-utils/get_goto_model_from_c.h>
#include <testing-utils/use_catch.h>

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
    its_inline_callees(goto_model, function, inline_limit, message_handler);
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
  const itst its = translate(code, "f");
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
  REQUIRE(contains(s, ": bitwise (loss), m | 1"));
  // m & 3 is m mod 4 for non-negative m only
  REQUIRE(contains(s, ": bitwise (loss), m & 3"));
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
  REQUIRE(contains(s, ": auxiliary, remainder of division by 8"));
  REQUIRE(contains(s, ": auxiliary, remainder of division by 3"));
  // the left shift and the sums may exceed the upper limit, but the sums
  // cannot become negative, as the remainders are non-negative
  REQUIRE(contains(s, "assumes 2*x + tmp6 <= 4294967295 (unsigned overflow"));
  REQUIRE(!contains(s, ">= 0 (unsigned overflow"));
  REQUIRE(contains(s, "(unsigned overflow in x << 1 (unsigned 32 bit)"));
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
