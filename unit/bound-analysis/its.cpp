/*******************************************************************\

Module: Unit tests for integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for integer transition systems

#include <bound-analysis/its.h>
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

static std::string name(its_vart variable)
{
  return std::string{"xyzw"[variable]};
}

TEST_CASE("its_polynomialt arithmetic", "[core][bound-analysis][its]")
{
  const its_polynomialt x = v(0);
  const its_polynomialt y = v(1);

  REQUIRE((x + c(1) - c(1)) == x);
  REQUIRE((x - x).is_zero());
  REQUIRE((x * y).degree() == 2);
  REQUIRE((x + c(3)).is_linear());
  REQUIRE(((x + y) * (x - y)) == (x * x - y * y));
  REQUIRE(((x + c(1)) * (x + c(1))).to_string(name) == "x^2 + 2*x + 1");
  REQUIRE((c(2) - x * y * c(3)).to_string(name) == "-3*x*y + 2");
  REQUIRE(c(0).to_string(name) == "0");
  REQUIRE((c(4) * x + c(6) * y + c(1)).content() == 2);
  REQUIRE((c(-2) * x).as_scaled_variable() == std::optional<its_vart>{0});
  REQUIRE(!(x + c(1)).as_scaled_variable().has_value());

  SECTION("substitution is simultaneous")
  {
    const std::map<its_vart, its_polynomialt> swap{{0, y}, {1, x + c(1)}};
    REQUIRE((x * y - y).substitute(swap) == (y * x + y - x - c(1)));
  }

  SECTION("renaming")
  {
    const std::vector<std::optional<its_vart>> renaming{2, 0};
    REQUIRE((x * y + x).rename(renaming) == (v(2) * v(0) + v(2)));
  }
}

TEST_CASE("its_constraintt normal form", "[core][bound-analysis][its]")
{
  const its_polynomialt x = v(0);
  const its_polynomialt y = v(1);

  // x > y is x - y >= 1
  const auto gt = its_constraintt::gt(x, y);
  REQUIRE(gt.kind() == its_constraintt::kindt::GE);
  REQUIRE(gt.to_string(name) == "x - y >= 1");

  // 2x + 4y <= 5 is x + 2y <= 2 over the integers
  const auto le = its_constraintt::le(c(2) * x + c(4) * y, c(5));
  REQUIRE(le.to_string(name) == "x + 2*y <= 2");

  // -x >= -3 is x <= 3
  REQUIRE(its_constraintt::ge(-x, c(-3)).to_string(name) == "x <= 3");
  // 2x >= 3 is x >= 2
  REQUIRE(its_constraintt::ge(c(2) * x, c(3)).to_string(name) == "x >= 2");
  // 2x = 3 has no integer solution
  REQUIRE(its_constraintt::eq(c(2) * x, c(3)).is_false());
  REQUIRE(its_constraintt::eq(c(2) * x, c(4)).to_string(name) == "x = 2");
  REQUIRE(its_constraintt::lt(c(1), c(2)).is_true());
  REQUIRE(its_constraintt::lt(c(2), c(2)).is_false());
  REQUIRE(gt.negate().to_string(name) == "x - y <= 0");
  REQUIRE(
    gt.substitute({{1, x - c(5)}}).kind() == its_constraintt::kindt::TRUE);
}

TEST_CASE("its_conjunctiont", "[core][bound-analysis][its]")
{
  const its_polynomialt x = v(0);
  const its_polynomialt y = v(1);
  auto no_ranges = [](its_vart) { return its_intervalt{}; };

  SECTION("redundant constraints are merged")
  {
    its_conjunctiont g;
    REQUIRE(g.add(its_constraintt::ge(x, c(0))));
    REQUIRE(g.add(its_constraintt::gt(x, c(2))));
    REQUIRE(g.add(its_constraintt::le(x, c(3))));
    REQUIRE(g.to_string(name) == "x = 3");
    REQUIRE(g.add(its_constraintt::le(x, c(3))));
    REQUIRE(g.constraints().size() == 1);
    REQUIRE(!g.add(its_constraintt::lt(x, c(3))));
    REQUIRE(g.is_false());
  }

  SECTION("contradictions are detected on the same left-hand side")
  {
    its_conjunctiont g;
    REQUIRE(g.add(its_constraintt::gt(x, y)));
    REQUIRE(!g.add(its_constraintt::ge(y, x)));
  }

  SECTION("implication by interval arithmetic")
  {
    its_conjunctiont g;
    g.add(its_constraintt::ge(x, c(1)));
    g.add(its_constraintt::ge(y, c(2)));
    REQUIRE(g.implies(its_constraintt::ge(x + y, c(3)), no_ranges));
    REQUIRE(!g.implies(its_constraintt::ge(x + y, c(4)), no_ranges));
    REQUIRE(g.implies(its_constraintt::ge(x - c(1), c(0)), no_ranges));
    REQUIRE(!g.implies(its_constraintt::le(x, c(5)), no_ranges));
    auto ranges = [](its_vart)
    { return its_intervalt{mp_integer{0}, mp_integer{10}}; };
    REQUIRE(g.implies(its_constraintt::le(x * y, c(100)), ranges));
    REQUIRE(g.implies(its_constraintt::ge(x * y, c(2)), ranges));
    REQUIRE(!g.implies(its_constraintt::le(x + y, c(19)), ranges));
  }

  SECTION("projection of univariate temporaries")
  {
    its_conjunctiont g;
    g.add(its_constraintt::ge(x, c(1)));
    g.add(its_constraintt::le(x, c(1)));
    g.add(its_constraintt::ge(y, x));
    REQUIRE(!g.project_univariate(0));
    REQUIRE(g.project_univariate(1) == false);
    its_conjunctiont h;
    h.add(its_constraintt::ge(x, c(1)));
    h.add(its_constraintt::ge(y, c(0)));
    REQUIRE(h.project_univariate(0));
    REQUIRE(h.to_string(name) == "y >= 0");
  }
}

/// Builds the ITS of `x = n; while(x > 0) x--;` with entry, loop and exit.
static itst countdown()
{
  itst its;
  its.function = "f";
  its_variable_infot n_info;
  n_info.name = "n";
  n_info.range.lower = 0;
  const its_vart n = its.add_variable(n_info);
  its_variable_infot x_info;
  x_info.name = "x";
  const its_vart x = its.add_variable(x_info);
  its_variable_infot y_info;
  y_info.name = "y";
  const its_vart y = its.add_variable(y_info);

  its_location_infot info;
  info.kind = its_location_infot::kindt::ENTRY;
  info.name = "start";
  const its_locationt start = its.add_location(info);
  info.kind = its_location_infot::kindt::LOOP_HEADER;
  info.name = "h";
  const its_locationt h = its.add_location(info);
  its.location(h).loops.insert(h);
  info.kind = its_location_infot::kindt::EXIT;
  info.name = "exit";
  const its_locationt exit = its.add_location(info);
  its.set_entry(start);
  its.set_exit(exit);

  its_transition_infot t;
  t.source = start;
  t.target = h;
  t.update[x] = v(n);
  its.add_transition(t);

  t = its_transition_infot{};
  t.source = h;
  t.target = h;
  t.guard.add(its_constraintt::gt(v(x), c(0)));
  t.update[x] = v(x) - c(1);
  t.update[y] = v(y) * v(x);
  its_side_conditiont side{
    its_side_conditiont::kindt::SIGNED_OVERFLOW,
    its_constraintt::ge(v(y) * v(x), c(-100)),
    source_locationt{},
    "y * x",
    {}};
  t.side_conditions.push_back(side);
  its.add_transition(t);

  t = its_transition_infot{};
  t.source = h;
  t.target = exit;
  t.guard.add(its_constraintt::le(v(x), c(0)));
  its.add_transition(t);
  return its;
}

TEST_CASE("itst transformations", "[core][bound-analysis][its]")
{
  itst its = countdown();
  REQUIRE(its.check_well_formed().empty());
  REQUIRE(its.state_variables().size() == 3);

  SECTION("slicing removes variables that do not reach a guard")
  {
    its.remove_irrelevant_variables();
    REQUIRE(its.variables().size() == 2);
    REQUIRE(!its.find_variable("y").has_value());
    // the side condition of the computation of y is gone
    REQUIRE(its.transition(1).side_conditions.empty());
    REQUIRE(its.check_well_formed().empty());
  }

  SECTION("slicing projects definitions of auxiliary variables away")
  {
    its_reasont aux;
    aux.kind = its_reasont::kindt::AUXILIARY;
    const its_vart q = its.add_temporary(aux, its_intervalt{});
    const its_vart r =
      its.add_temporary(aux, its_intervalt{mp_integer{0}, mp_integer{1}});
    // y := x mod 2, where x = 2 q + r and 0 <= r <= 1
    auto &t = its.transition(1);
    t.guard.add(its_constraintt::eq(v(1), c(2) * v(q) + v(r)));
    t.guard.add(its_constraintt::ge(v(r), c(0)));
    t.guard.add(its_constraintt::le(v(r), c(1)));
    t.update[2] = v(r);
    itst sliced = its;
    sliced.remove_irrelevant_variables();
    // y does not reach a guard, so the definition does not matter
    REQUIRE(sliced.variables().size() == 2);
    REQUIRE(
      sliced.transition(1).guard.to_string(
        [&sliced](its_vart w) { return sliced.variable_name(w); }) == "x >= 1");

    // x := x / 2 makes the quotient, and with it the definition, relevant
    its.transition(1).update[1] = v(q);
    its.remove_irrelevant_variables();
    REQUIRE(its.variables().size() == 4);
    REQUIRE(its.check_well_formed().empty());
    const std::string guard = its.transition(1).guard.to_string(
      [&its](its_vart w) { return its.variable_name(w); });
    REQUIRE(guard.find("x - 2*tmp1 - tmp2 = 0") != std::string::npos);
  }

  SECTION("a condition on an auxiliary variable is not a definition")
  {
    its_reasont aux;
    aux.kind = its_reasont::kindt::AUXILIARY;
    const its_vart q = its.add_temporary(aux, its_intervalt{});
    const its_vart r =
      its.add_temporary(aux, its_intervalt{mp_integer{0}, mp_integer{1}});
    // if((x & 1) == y) where y does not occur elsewhere
    auto &t = its.transition(1);
    t.guard.add(its_constraintt::eq(v(1), c(2) * v(q) + v(r)));
    t.guard.add(its_constraintt::ge(v(r), c(0)));
    t.guard.add(its_constraintt::le(v(r), c(1)));
    t.guard.add(its_constraintt::eq(v(r), v(2)));
    its.remove_irrelevant_variables();
    REQUIRE(its.variables().size() == 5);
  }

  SECTION("range facts")
  {
    its.add_range_facts();
    REQUIRE(its.transition(0).guard.to_string(name) == "x >= 0");
  }

  SECTION("statistics")
  {
    const auto stats = its.statistics();
    REQUIRE(stats.loops == 1);
    REQUIRE(stats.exact_loops == 1);
    REQUIRE(stats.transitions == 3);
    REQUIRE(stats.exact_transitions == 3);
  }

  SECTION("a temporary with a precision-losing reason")
  {
    its_reasont reason;
    reason.kind = its_reasont::kindt::POINTER;
    reason.description = "*p";
    const its_vart tmp = its.add_temporary(reason, its_intervalt{});
    its.transition(1).update[1] = v(tmp);
    REQUIRE(!its.is_exact(1));
    REQUIRE(its.statistics().exact_loops == 0);
    REQUIRE(its.variable_name(tmp) == "tmp1");
    // the loss is reported for the loop
    const auto losses = its.loop_losses(1);
    REQUIRE(losses.size() == 1);
    REQUIRE(losses.front().description == "*p");
    std::ostringstream out;
    its.output(out);
    REQUIRE(
      out.str().find(
        "Loops:\n  h: inexact\n    control loss: pointer, *p at ") !=
      std::string::npos);
    REQUIRE(its.loop_control_losses(1).size() == 1);
    REQUIRE(its.statistics().control_exact_loops == 0);
  }

  SECTION("a loss that does not affect the control of the loop")
  {
    its_reasont reason;
    reason.kind = its_reasont::kindt::POINTER;
    reason.description = "*q";
    const its_vart tmp = its.add_temporary(reason, its_intervalt{});
    // y does not reach the guard of the loop
    its.transition(1).update[2] = v(tmp);
    REQUIRE(its.loop_losses(1).size() == 1);
    REQUIRE(its.loop_control_losses(1).empty());
    const auto stats = its.statistics();
    REQUIRE(stats.exact_loops == 0);
    REQUIRE(stats.control_exact_loops == 1);
    std::ostringstream out;
    its.output(out);
    REQUIRE(
      out.str().find("Loops:\n  h: control exact\n    loss: pointer, *q at ") !=
      std::string::npos);
  }

  SECTION("assumptions")
  {
    its_assumptiont valid;
    valid.kind = its_assumptiont::kindt::VALID_POINTER;
    valid.description = "p points into a live object";
    valid.variables = {1};
    its_assumptiont no_alias;
    no_alias.kind = its_assumptiont::kindt::NO_ALIAS;
    no_alias.description = "*q does not modify y";
    no_alias.variables = {2};
    its.transition(1).assumptions = {valid, no_alias};
    REQUIRE(its.check_well_formed().empty());
    REQUIRE(!valid.is_optimistic());
    REQUIRE(no_alias.is_optimistic());
    // assumptions do not affect exactness, but optimistic ones are counted
    auto stats = its.statistics();
    REQUIRE(stats.exact_loops == 1);
    REQUIRE(stats.exact_loops_with_optimistic_assumptions == 1);
    // the assumption concerns y, which the loop does not use
    REQUIRE(stats.control_exact_loops_with_optimistic_assumptions == 0);
    REQUIRE(stats.assumptions == 2);
    std::ostringstream out;
    its.output(out);
    REQUIRE(
      out.str().find("    assumes no alias: *q does not modify y at ") !=
      std::string::npos);
    // slicing removes y, and with it the assumption about y only
    its.remove_irrelevant_variables();
    REQUIRE(its.transition(1).assumptions.size() == 1);
    REQUIRE(
      its.transition(1).assumptions.front().kind ==
      its_assumptiont::kindt::VALID_POINTER);
    stats = its.statistics();
    REQUIRE(stats.exact_loops_with_optimistic_assumptions == 0);
    // an assumption about x, which the loop guard uses
    no_alias.variables = {1};
    its.transition(1).assumptions.push_back(no_alias);
    stats = its.statistics();
    REQUIRE(stats.exact_loops_with_optimistic_assumptions == 1);
    REQUIRE(stats.control_exact_loops_with_optimistic_assumptions == 1);
  }

  SECTION("printing")
  {
    std::ostringstream out;
    its.output(out);
    REQUIRE(
      out.str().find("    guard: x >= 1\n    update: x := x - 1, y := x*y\n") !=
      std::string::npos);
    REQUIRE(
      out.str().find("assumes x*y >= -100 (signed overflow in y * x") !=
      std::string::npos);
  }
}

TEST_CASE(
  "itst merging of duplicate transitions",
  "[core][bound-analysis][its]")
{
  itst its = countdown();
  its_transition_infot copy = its.transition(1);
  its_reasont reason;
  reason.kind = its_reasont::kindt::POINTER;
  reason.goto_location_number = 7;
  reason.branch_taken = true;
  its.transition(1).dropped_conditions.push_back(reason);
  reason.branch_taken = false;
  copy.dropped_conditions.push_back(reason);
  its_assumptiont assumption;
  assumption.kind = its_assumptiont::kindt::VALID_POINTER;
  assumption.variables = {1};
  copy.assumptions.push_back(assumption);
  its.add_transition(copy);
  REQUIRE(its.transitions().size() == 4);

  its.merge_duplicate_transitions();
  REQUIRE(its.transitions().size() == 3);
  // both directions of the branch are covered: the dropped condition does
  // not matter
  REQUIRE(its.transition(1).dropped_conditions.empty());
  REQUIRE(its.transition(1).side_conditions.size() == 1);
  // the assumption of either transition is kept
  REQUIRE(its.transition(1).assumptions.size() == 1);
}
