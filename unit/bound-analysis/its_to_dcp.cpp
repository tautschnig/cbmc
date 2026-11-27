/*******************************************************************\

Module: Unit tests for the abstraction of ITSs into DCPs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for the abstraction of integer transition systems into
/// difference constraint programs, one test per step of its_to_dcp.h

#include <util/message.h>

#include <bound-analysis/goto_to_its.h>
#include <bound-analysis/its_contextualize.h>
#include <bound-analysis/its_solver.h>
#include <bound-analysis/its_to_dcp.h>
#include <testing-utils/get_goto_model_from_c.h>
#include <testing-utils/use_catch.h>

#include <set>
#include <sstream>

/// Translates \p function of the C program \p code into an ITS.
static itst translate(const std::string &code, const irep_idt &function)
{
  goto_modelt goto_model = get_goto_model_from_c(code);
  goto_model.goto_functions.update();
  null_message_handlert message_handler;
  return goto_to_its(goto_model, function, {}, message_handler);
}

/// The abstraction of \p function of \p code, and its DCP as text.
struct abstractiont
{
  itst its;
  its_to_dcp_resultt result;
  std::string text;

  abstractiont(
    const std::string &code,
    const irep_idt &function,
    const its_to_dcp_optionst &options = {})
    : its(translate(code, function))
  {
    null_message_handlert message_handler;
    result = its_to_dcp(its, options, message_handler);
    std::ostringstream out;
    result.dcp.output(out);
    text = out.str();
  }

  bool contains(const std::string &s) const
  {
    return text.find(s) != std::string::npos;
  }
};

static const char *declarations = R"(
_Bool nondet_bool(void);
int main() { return 0; }
)";

TEST_CASE(
  "Abstraction: norms from guards",
  "[core][bound-analysis][its-to-dcp]")
{
  // [T] p. 31 step 1: a > b gives a - b, a >= b gives a + 1 - b; the
  // parameters are never assigned, so their entry values are symbolic
  // constants
  const abstractiont a{
    std::string{declarations} + R"(
void f(int n, int m)
{
  for(int i = 0; i < n; i++) ;
  for(int j = 0; j <= m; j++) ;
})",
    "f"};
  REQUIRE(a.result.dcp.check_well_formed().empty());
  REQUIRE(a.contains("var [-i + n] [-j + m + 1]\n"));
  REQUIRE(a.contains("const max(n, 0) max(m, 0)\n"));
  REQUIRE(a.contains("{ [-i + n]' <= max(n, 0) }"));
  REQUIRE(a.contains("{ [-i + n]' <= [-i + n] - 1 }"));
  REQUIRE(a.contains("{ [-j + m + 1]' <= max(m, 0) + 1 }"));
  REQUIRE(a.contains("{ [-j + m + 1]' <= [-j + m + 1] - 1 }"));
  // the exit conditions i >= n and j > m give no norms, as these would not
  // decrease
  REQUIRE_FALSE(a.contains("[i - n"));
  const its_normt *n = a.result.find_norm("max(n, 0)");
  REQUIRE(n != nullptr);
  REQUIRE(n->is_constant);
}

TEST_CASE(
  "Abstraction: conditions with !=",
  "[core][bound-analysis][its-to-dcp]")
{
  // the ITS splits i != n into i < n and i > n; only n - i decreases
  const abstractiont a{
    std::string{declarations} + R"(
void f(int n)
{
  for(int i = 0; i != n; i++) ;
})",
    "f"};
  REQUIRE(a.contains("var [-i + n]\n"));
  REQUIRE(a.contains("{ [-i + n]' <= [-i + n] - 1 }"));
  // on the path with i > n, n - i is not positive, so no decrement
  REQUIRE(a.contains("{ [-i + n]' <= [-i + n] }"));
}

TEST_CASE(
  "Abstraction: symbolic increments",
  "[core][bound-analysis][its-to-dcp]")
{
  // [T] Sect. 4.1.4
  const abstractiont a{
    std::string{declarations} + R"(
void f(unsigned n, unsigned m)
{
  unsigned x = 0;
  for(unsigned i = 0; i < n; i++)
    x = x + m;
  while(x > 0)
    x--;
})",
    "f"};
  REQUIRE(a.contains("[x]' <= [x] + m"));
  REQUIRE(a.contains("[x]' <= [x] - 1"));
}

TEST_CASE("Abstraction: shifted norms", "[core][bound-analysis][its-to-dcp]")
{
  // [T] Sect. 4.1.1: a decrement by 3 adds the norm i + 2, which decreases
  // by 3 whenever i > 0
  const abstractiont a{
    std::string{declarations} + R"(
void f(int n)
{
  for(int i = n; i > 0; i -= 3) ;
})",
    "f"};
  REQUIRE(a.contains("var [i] [i + 2]\n"));
  REQUIRE(a.contains("{ [i]' <= [i] - 1, [i + 2]' <= [i + 2] - 3 }"));
  REQUIRE(a.contains("[i + 2]' <= max(n, 0) + 2"));

  its_to_dcp_optionst options;
  options.shifted_norms = false;
  const abstractiont b{
    std::string{declarations} + R"(
void f(int n)
{
  for(int i = n; i > 0; i -= 3) ;
})",
    "f",
    options};
  REQUIRE(b.contains("var [i]\n"));
}

TEST_CASE(
  "Abstraction: semantic constraints",
  "[core][bound-analysis][its-to-dcp]")
{
  // the ITS encodes x / 2 with an auxiliary quotient; the solver shows that
  // [x] decreases (no log norms: the bound is linear)
  const abstractiont a{
    std::string{declarations} + R"(
void f(unsigned n)
{
  unsigned x = n;
  while(x > 0)
    x = x / 2;
})",
    "f"};
  REQUIRE(a.contains("{ [x]' <= [x] - 1 }"));
  REQUIRE(a.result.statistics.semantic_constraints >= 1);
  REQUIRE(a.result.statistics.solver.sat_calls >= 1);

  its_to_dcp_optionst options;
  options.semantic_constraints = false;
  const abstractiont b{
    std::string{declarations} + R"(
void f(unsigned n)
{
  unsigned x = n;
  while(x > 0)
    x = x / 2;
})",
    "f",
    options};
  REQUIRE_FALSE(b.contains("[x]' <= [x] - 1"));
}

TEST_CASE(
  "Abstraction: constant auxiliary temporaries",
  "[core][bound-analysis][its-to-dcp]")
{
  // the ITS keeps 128 / 2 as a division with auxiliary temporaries; the
  // quotient is fixed to 64 by the guard
  const abstractiont a{
    std::string{declarations} + R"(
void f(int n)
{
  for(int i = 0; i < n; i += 128 / 2) ;
})",
    "f"};
  REQUIRE(a.contains("[-i + n + 63]' <= [-i + n + 63] - 64"));
}

TEST_CASE(
  "Abstraction: guard propagation",
  "[core][bound-analysis][its-to-dcp]")
{
  // [T] Fig. 1.5: i is decremented after the inner loop; i > 0 holds at the
  // inner loop header, as it holds when the inner loop is entered and the
  // inner loop does not change i
  const abstractiont a{
    std::string{declarations} + R"(
void f(int n)
{
  int i = n;
  int x = n + 1;
  while(i > 0)
  {
    x--;
    while(x > 0 && nondet_bool())
      x--;
    x++;
    i--;
  }
})",
    "f"};
  REQUIRE(a.contains("[i]' <= [i] - 1"));
}

TEST_CASE(
  "Abstraction: clean-up for well-definedness",
  "[core][bound-analysis][its-to-dcp]")
{
  // n is read through a pointer at a variable offset, so [n - i] gets no
  // constraint on entry and its constraints in the loop are removed ([T]
  // p. 32)
  const abstractiont a{
    std::string{declarations} + R"(
void f(int *p, int k)
{
  int n = p[k];
  for(int i = 0; i < n; i++) ;
})",
    "f"};
  REQUIRE(a.result.dcp.check_well_formed().empty());
  REQUIRE(a.result.dcp.variables().empty());
  REQUIRE(a.result.statistics.removed_constraints >= 1);
}

TEST_CASE(
  "Abstraction: decrements instead of resets",
  "[core][bound-analysis][its-to-dcp]")
{
  // len = min(bytes, 256): on the path with bytes < 256, bytes - len is 0,
  // which is also at most bytes - 1
  const abstractiont a{
    std::string{declarations} + R"(
void f(int bytes)
{
  while(bytes > 0)
  {
    int len = bytes < 256 ? bytes : 256;
    for(int i = 0; i < len; i++) ;
    bytes -= len;
  }
})",
    "f"};
  REQUIRE(a.contains("[bytes - len]' <= [bytes] - 256"));
  REQUIRE(a.contains("[bytes - len]' <= [bytes] - 1"));
  REQUIRE_FALSE(a.contains("[bytes - len]' <= 0"));
}

TEST_CASE(
  "Abstraction: side conditions as premises",
  "[core][bound-analysis][its-to-dcp]")
{
  // the guard only says x >= 1; the side condition of the unsigned
  // subtraction (no wrap-around) gives x >= 2, so the full decrement holds
  const abstractiont a{
    std::string{declarations} + R"(
void f(unsigned n)
{
  unsigned x = n;
  while(x > 0 && nondet_bool())
    x -= 2;
})",
    "f"};
  REQUIRE(a.contains("[x]' <= [x] - 2"));
}

TEST_CASE("Contextualization", "[core][bound-analysis][its-to-dcp]")
{
  // the last iteration of the outer loop (cnum reaches limit inside the
  // inner loop) can only be followed by the exit
  const itst its = translate(
    std::string{declarations} + R"(
void f(int limit)
{
  for(int cnum = 0; cnum < limit; cnum++)
    if(nondet_bool())
      for(; cnum < limit; cnum++)
        if(nondet_bool())
          break;
})",
    "f");
  null_message_handlert message_handler;
  its_solvert solver{its, message_handler};
  const auto refined = contextualize(its, solver, 1000);
  REQUIRE(refined.has_value());
  REQUIRE(refined->its.check_well_formed().empty());
  REQUIRE(
    refined->transition_origin.size() == refined->its.transitions().size());
  REQUIRE(refined->location_origin.size() == refined->its.locations().size());
  REQUIRE(refined->its.locations().size() > its.locations().size());

  // some pair of transitions is infeasible, so fewer than all pairs remain
  std::size_t pairs = 0;
  for(const auto &t : its.transitions())
  {
    if(t.source == its.entry())
    {
      ++pairs;
      continue;
    }
    for(const auto &u : its.transitions())
      pairs += u.target == t.source ? 1 : 0;
  }
  REQUIRE(refined->its.transitions().size() < pairs);

  // too large
  REQUIRE_FALSE(contextualize(its, solver, 1).has_value());
}

TEST_CASE(
  "Abstraction: norms that print alike get distinct atoms",
  "[core][bound-analysis][its-to-dcp]")
{
  // x is reset to its entry value in the loop, so the norm x - i derives
  // the norm x#entry - i, which name_of prints like x - i (as the memory
  // abstraction produces for locations that are reloaded)
  itst its;
  its_variable_infot info;
  info.range = its_intervalt{mp_integer{-1000}, mp_integer{1000}};
  info.name = "i";
  const its_vart i = its.add_variable(info);
  info.name = "x";
  const its_vart x = its.add_variable(info);
  info.kind = its_variable_infot::kindt::ENTRY_VALUE;
  info.name = "x#entry";
  info.entry_value_of = x;
  const its_vart x_entry = its.add_variable(info);

  its_location_infot location;
  location.kind = its_location_infot::kindt::ENTRY;
  location.name = "start";
  const its_locationt start = its.add_location(location);
  location.kind = its_location_infot::kindt::EXIT;
  location.name = "exit";
  const its_locationt exit = its.add_location(location);
  location.kind = its_location_infot::kindt::LOOP_HEADER;
  location.name = "h";
  const its_locationt h = its.add_location(location);
  its.location(h).loops = {h};
  its.set_entry(start);
  its.set_exit(exit);

  const auto var = [](its_vart v) { return its_polynomialt::variable(v); };
  const auto constant = [](int c)
  { return its_polynomialt::constant(mp_integer{c}); };
  its_transition_infot t;
  t.source = start;
  t.target = h;
  t.update = {{i, constant(0)}, {x_entry, var(x)}};
  its.add_transition(t);
  t = its_transition_infot{};
  t.source = h;
  t.target = h;
  t.guard.add(its_constraintt::gt(var(x), var(i)));
  t.update = {{i, var(i) + constant(1)}, {x, var(x_entry)}};
  its.add_transition(t);
  t = its_transition_infot{};
  t.source = h;
  t.target = exit;
  t.guard.add(its_constraintt::le(var(x), var(i)));
  its.add_transition(t);
  REQUIRE(its.check_well_formed().empty());

  null_message_handlert message_handler;
  const its_to_dcp_resultt result = its_to_dcp(its, {}, message_handler);
  REQUIRE(result.dcp.check_well_formed().empty());
  // both norms are variables of the DCP, under distinct names
  std::set<std::string> names;
  for(dcp_atomt a = 0; a < result.dcp.number_of_atoms(); ++a)
    REQUIRE(names.insert(id2string(result.dcp.atom(a).name)).second);
  std::ostringstream out;
  result.dcp.output(out);
  INFO(out.str());
  REQUIRE(names.count("[-i + x]") == 1);
  REQUIRE(names.count("[-i + x#entry]") == 1);
}
