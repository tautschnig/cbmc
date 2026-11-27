/*******************************************************************\

Module: Unit tests for the export of integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for the export of integer transition systems

#include <bound-analysis/its.h>
#include <bound-analysis/its_export.h>
#include <testing-utils/use_catch.h>

#include <sstream>

static its_polynomialt c(int value)
{
  return its_polynomialt::constant(mp_integer{value});
}

static its_polynomialt v(its_vart variable)
{
  return its_polynomialt::variable(variable);
}

/// `x = n; while(x > 0) { x--; y = nondet; }` with names that need
/// sanitising, and optionally cost x on the loop transition.
static itst example(bool with_cost)
{
  itst its;
  its_variable_infot info;
  info.name = "n";
  const its_vart n = its.add_variable(info);
  info.name = "x#1";
  const its_vart x = its.add_variable(info);
  info.name = "and";
  const its_vart y = its.add_variable(info);
  its_reasont reason;
  reason.kind = its_reasont::kindt::NONDET;
  const its_vart tmp = its.add_temporary(reason, its_intervalt{});
  const its_vart guard_only = its.add_temporary(reason, its_intervalt{});

  its_location_infot location;
  location.kind = its_location_infot::kindt::ENTRY;
  location.name = "start";
  const its_locationt start = its.add_location(location);
  location.kind = its_location_infot::kindt::LOOP_HEADER;
  location.name = "h";
  const its_locationt h = its.add_location(location);
  its.set_entry(start);

  its_transition_infot t;
  t.source = start;
  t.target = h;
  t.update[x] = v(n);
  its.add_transition(t);

  t = its_transition_infot{};
  t.source = h;
  t.target = h;
  t.guard.add(its_constraintt::gt(v(x), c(0)));
  t.guard.add(its_constraintt::ge(v(guard_only), v(x)));
  t.update[x] = v(x) - c(1);
  t.update[y] = v(tmp);
  if(with_cost)
    t.cost = v(x);
  its.add_transition(t);
  return its;
}

TEST_CASE("ITS export in ARI format", "[core][bound-analysis][its]")
{
  std::ostringstream out;
  output_its_ari(example(false), out);
  // names are sanitised, and the temporary occurring in the guard only is
  // bound by an existential quantifier
  REQUIRE(
    out.str() ==
    "(format LCTRS)\n"
    "(theory Ints)\n"
    "(fun start (-> Int Int Int Int))\n"
    "(fun h (-> Int Int Int Int))\n"
    "(entrypoint start)\n"
    "(rule (start n x_1 v_and) (h n n v_and))\n"
    "(rule (h n x_1 v_and) (h n (+ x_1 (- 1)) tmp1) :guard (exists "
    "((tmp2 Int)) (and (>= x_1 1) (<= (+ x_1 (* (- 1) tmp2)) 0))))\n");
}

TEST_CASE("ITS export of costs in ARI format", "[core][bound-analysis][its]")
{
  std::ostringstream out;
  output_its_ari(example(true), out);
  const std::string s = out.str();
  // a counter argument is added, and the costed transition goes through a
  // counting loop
  REQUIRE(s.find("(fun h (-> Int Int Int Int Int))\n") != std::string::npos);
  REQUIRE(
    s.find("(fun h_cost_t1 (-> Int Int Int Int Int))\n") != std::string::npos);
  REQUIRE(
    s.find("(rule (h n x_1 v_and cost_counter) (h_cost_t1 n (+ x_1 (- 1)) "
           "tmp1 (+ x_1 (- 2)))") != std::string::npos);
  REQUIRE(
    s.find("(rule (h_cost_t1 n x_1 v_and cost_counter) (h_cost_t1 n x_1 v_and "
           "(+ cost_counter (- 1))) :guard (>= cost_counter 1))\n") !=
    std::string::npos);
  REQUIRE(
    s.find("(rule (h_cost_t1 n x_1 v_and cost_counter) (h n x_1 v_and "
           "cost_counter) :guard (<= cost_counter 0))\n") != std::string::npos);
}

TEST_CASE("ITS export in KoAT format", "[core][bound-analysis][its]")
{
  std::ostringstream out;
  output_its_koat(example(true), out);
  REQUIRE(
    out.str() ==
    "(GOAL COMPLEXITY)\n"
    "(STARTTERM (FUNCTIONSYMBOLS start))\n"
    "(VAR n x_1 v_and tmp1 tmp2)\n"
    "(RULES\n"
    "  start(n,x_1,v_and) -> h(n,n,v_and)\n"
    "  h(n,x_1,v_and) -{x_1}> h(n,x_1 - 1,tmp1) :|: x_1 >= 1 && "
    "x_1 - tmp2 <= 0\n"
    ")\n");
}
